#pragma once

#include "hw/audio_out.hpp"
#include "nes_scaler.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>

namespace emu {

// Called on Core 1 after scaling the NES frame into the 480x480 RGB565 buffer,
// right before flushing to M5.Display.
using OverlayDrawFn = std::function<void(uint16_t* fb_rgb565, int width, int height, float fps, bool rotate180)>;

class NesRunner {
public:
    static constexpr int kStateSlots = 4;

    NesRunner();
    ~NesRunner();

    bool init(hw::AudioOut* audio);
    bool loadRom(const std::string& rom_path, std::string* err_out = nullptr);
    void unloadRom();
    bool isLoaded() const { return loaded_; }

    // Execute one NES frame (~16.67ms paced) on Core 0 and dispatch video to Core 1.
    // Returns when the frame is complete; the core is idle between calls.
    void stepFrame(uint8_t pad_mask);

    void softReset();
    bool saveState(int slot);
    bool loadState(int slot);
    bool hasState(int slot) const;

    // DIP switches. Only settings with two or more choices are counted; 0 = no DIP menu.
    int dipSettingCount() const;
    const char* dipSettingName(int index) const;
    const char* dipChoiceName(int index) const; // current choice
    void stepDip(int index, int dir);           // dir: -1 or +1, wraps around
    bool saveDip();                             // true if written to SD

    void setScaleMode(ScaleMode mode, bool virtual_pad_active);
    ScaleMode scaleMode() const { return scaler_.scaleMode(); }

    void setOverlayCallback(OverlayDrawFn fn);
    void setShowFps(bool show) { show_fps_ = show; }
    bool showFps() const { return show_fps_; }

    // Wait until Core 1 finishes pushing any in-flight frame (call before opening pause menu).
    void syncRender();

    // Access an upright 480x480 RGB565 snapshot of the latest frame (for pause menu background).
    const uint16_t* snapshotFramebuffer();
    float currentFps() const { return current_fps_; }
    const std::string& currentRomPath() const { return rom_path_; }

private:
    // The puNES part, in nes_core_punes.cpp
    void coreInit();
    bool coreLoad(std::string* err_out); // takes the ROM from rom_buf_
    void coreUnload();                   // also writes the battery save
    // Runs one frame and fills audio_frame_. Returns the number of samples.
    size_t coreRunFrame(uint8_t pad_mask, int64_t& emu_us, int64_t& apu_us);
    void coreReset();
    void coreSetAudioRate(int ppm); // rate control, +-1000 ppm; called by nes_emu between frames
    bool coreSaveState(int slot);
    bool coreLoadState(int slot);
    // Split audio (puNES, VRC7): nes_apu replays the ring and adds the expansion sound to a frame.
    void coreAudioWork();
    void coreAudioMix(int16_t* pcm, size_t count, uint32_t frame);
    void coreAudioDrain();       // waits until nes_apu replayed everything; nes_emu must be idle
    uint32_t coreRingWaits() const;
    std::string statePath(int slot) const;

    // nes_emu (Core 0): runs the frames. nes_apu (Core 1): feeds the speaker.
    static void emuTaskEntry(void* arg);
    void emuLoop();
    void pushAudio(const int16_t* pcm, size_t count, uint32_t frame);
    static void apuTaskEntry(void* arg);
    void apuLoop();

    static void renderTaskEntry(void* arg);
    void renderLoop();
    void initBlitDma();
    void blitToDisplay(int row_begin, int row_end);
    bool startBlit(uint16_t* dst, const uint16_t* src, size_t bytes);
    void waitBlit();
    static void copyRows(uint16_t* dst, const uint16_t* src, size_t bytes);
    void drawRows(const uint8_t* src, bool clear_bars, int row_begin, int row_end);
    int overlayRows(int ranges[2][2]) const;

    hw::AudioOut* audio_ = nullptr;
    bool loaded_ = false;
    uint8_t* rom_buf_ = nullptr;
    size_t rom_size_ = 0;
    std::string rom_path_;

    NesScaler scaler_;
    // 256x240 color indices. The core writes one buffer while Core 1 reads the other.
    uint8_t* frame_buf_[2] = {};
    const uint8_t* last_frame_ = nullptr; // most recently completed frame, displayed or not
    uint16_t* out_fb_ = nullptr;     // 480x480 RGB565 in PSRAM (pause snapshot / fallback)
    uint16_t* dsi_fb_ = nullptr;     // Direct ST7102 MIPI-DSI RGB565 framebuffer (zero-copy)
    bool dsi_rot180_ = false;
    bool overlay_pad_ = false;  // the touch pad is drawn over the picture
    void* blit_dma_ = nullptr;       // async_memcpy handle for out_fb_ -> dsi_fb_; nullptr = use the CPU
    void* blit_done_sem_ = nullptr;
    static constexpr int kStripRows = 16;  // even, see startBlit()
    uint16_t* strip_[2] = {};        // rows on their way to dsi_fb_, internal RAM
    uint16_t* blit_dst_ = nullptr;   // the copy in progress, for waitBlit()
    const uint16_t* blit_src_ = nullptr;
    size_t blit_bytes_ = 0;
    volatile bool need_clear_bars_ = true;
    int16_t audio_frame_[hw::AudioOut::kMaxSamplesPerFrame] = {};

    void* emu_task_ = nullptr;
    void* emu_go_sem_ = nullptr;
    void* emu_done_sem_ = nullptr;
    volatile uint8_t emu_pad_ = 0;
    int64_t emu_us_ = 0;     // written by nes_emu, read after emu_done_sem_
    int64_t emu_apu_us_ = 0;
    int applied_ppm_ = 0;    // nes_emu only
    uint32_t audio_frame_no_ = 0; // set by coreRunFrame(); 0 = the samples are complete

    // One NES frame of samples per entry. nes_emu writes, nes_apu reads.
    struct AudioFrame {
        uint32_t frame; // for coreAudioMix()
        uint16_t count;
        int16_t pcm[hw::AudioOut::kMaxSamplesPerFrame];
    };
    static constexpr uint32_t kAudioFrames = 4;
    AudioFrame* audio_fifo_ = nullptr;
    void* apu_task_ = nullptr;
    std::atomic<uint32_t> audio_head_{0};
    std::atomic<uint32_t> audio_tail_{0};
    std::atomic<int> audio_ppm_{0};
    std::atomic<uint32_t> audio_submit_us_{0};
    std::atomic<uint32_t> audio_synth_us_{0}; // coreAudioWork() and coreAudioMix() in nes_apu
    std::atomic<uint32_t> audio_drops_{0};
    std::atomic<uint32_t> audio_underruns_{0};
    std::atomic<int32_t> audio_level_{0}; // samples buffered, smoothed

    OverlayDrawFn overlay_fn_;
    bool show_fps_ = false;

    // Cross-core synchronization (Core 0 -> Core 1)
    void* frame_ready_sem_ = nullptr;
    void* frame_done_sem_ = nullptr;
    void* render_task_ = nullptr;
    volatile bool render_stop_ = false;

    const uint8_t* volatile pending_src_ = nullptr;

    // Timing / FPS & Profiling
    int64_t next_frame_us_ = 0;
    int64_t fps_window_start_us_ = 0;
    int fps_frame_count_ = 0;
    float current_fps_ = 60.0f;

    int64_t prof_emu_us_ = 0;
    int64_t prof_apu_us_ = 0;
    int64_t prof_submit_us_ = 0;
    int64_t prof_synth_us_ = 0;
    int64_t prof_wait_us_ = 0;
    volatile int64_t prof_c1_busy_us_ = 0;
    volatile int64_t prof_c1_dma_us_ = 0;
    int prof_frames_ = 0;
    int prof_skipped_ = 0; // frames not displayed because Core 1 was still busy
};

} // namespace emu
