#pragma once

#include "hw/audio_out.hpp"
#include "nes_scaler.hpp"

#include <cstdint>
#include <functional>
#include <string>

struct nes_s;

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
    bool isLoaded() const { return nes_ != nullptr; }

    // Execute one NES frame (~16.67ms paced) on Core 0 and dispatch video to Core 1.
    void stepFrame(uint8_t pad_mask);

    void softReset();
    bool saveState(int slot);
    bool loadState(int slot);
    bool hasState(int slot) const;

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
    static void onFrameReady(const uint8_t* frame_data, int pitch, void* user_ctx);
    static void onPaletteUpdate(const uint8_t* rgb888, int count, void* user_ctx);
    static void renderTaskEntry(void* arg);
    void renderLoop();

    hw::AudioOut* audio_ = nullptr;
    nes_s* nes_ = nullptr;
    uint8_t* rom_buf_ = nullptr;
    size_t rom_size_ = 0;
    std::string rom_path_;

    NesScaler scaler_;
    uint8_t* src_copy_fb_ = nullptr; // 256x240 8-bit snapshot in internal SRAM for Core 1
    uint16_t* out_fb_ = nullptr;     // 480x480 RGB565 in PSRAM (pause snapshot / fallback)
    uint16_t* dsi_fb_ = nullptr;     // Direct ST7102 MIPI-DSI RGB565 framebuffer (zero-copy)
    bool dsi_rot180_ = false;
    volatile bool need_clear_bars_ = true;
    int16_t audio_frame_[hw::AudioOut::kMaxSamplesPerFrame] = {};
    bool odd_frame_ = false;

    OverlayDrawFn overlay_fn_;
    bool show_fps_ = false;

    // Cross-core synchronization (Core 0 -> Core 1)
    void* frame_ready_sem_ = nullptr;
    void* frame_done_sem_ = nullptr;
    void* render_task_ = nullptr;
    volatile bool render_stop_ = false;

    const uint8_t* volatile pending_src_ = nullptr;
    volatile int pending_pitch_ = 0;

    // Timing / FPS & Profiling
    int64_t next_frame_us_ = 0;
    int64_t fps_window_start_us_ = 0;
    int fps_frame_count_ = 0;
    float current_fps_ = 60.0f;

    int64_t prof_emu_us_ = 0;
    int64_t prof_apu_us_ = 0;
    int64_t prof_wait_us_ = 0;
    volatile int64_t prof_scale_us_ = 0;
    volatile int64_t prof_disp_us_ = 0;
    int prof_frames_ = 0;
};

} // namespace emu
