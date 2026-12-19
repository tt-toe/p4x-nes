#include "nes_runner.hpp"
#include "rom_archive.hpp"

#include "builtin_roms.hpp"
#include "hw/board_p4x.hpp"
#include "nes_paths.hpp"
#include "perf_stats.hpp"

#include <M5Unified.h>
#include <sdkconfig.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
#include <cstdio>
#include <cstring>
#include <esp_async_memcpy.h>
#include <esp_attr.h>
#include <esp_cache.h>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <sys/stat.h>

namespace emu {

namespace {
const char* TAG = "nes_runner";
constexpr size_t kMaxRomBytes = 8 * 1024 * 1024; // 8 MiB max ROM in 32 MiB PSRAM
constexpr int64_t kFramePeriodUs = 16667;        // 60.0 Hz NTSC
constexpr int kEmuPriority = 5;                  // Core 0, alone there apart from system tasks
constexpr int kApuPriority = 7;                  // Core 1, below the speaker task (8)
constexpr int kMainPriority = 6;                 // Core 1, above nes_render (5)
constexpr uint32_t kEmuStack = 6144;  // puNES uses about 1 KB

// Rate control (AGENTS.md 4.2): samples buffered here and in the speaker queue
constexpr int32_t kFrameSamples = 368;
constexpr int32_t kAudioTarget = kFrameSamples * 5 / 2; // speaker queue full, local FIFO half full
constexpr int kMaxPpm = 1000;

#if CONFIG_P4X_PERF_LOG
constexpr int kPerfWindowFrames = 600;
FrameTimeStats s_perf_c0; // Core 0 emulation + audio synthesis per frame, without any waiting
#endif
} // namespace

NesRunner::NesRunner() = default;

NesRunner::~NesRunner() {
    unloadRom();
    for (void** task : {&emu_task_, &apu_task_}) {
        if (*task) {
            vTaskDelete(static_cast<TaskHandle_t>(*task));
            *task = nullptr;
        }
    }
    for (void** sem : {&emu_go_sem_, &emu_done_sem_}) {
        if (*sem) {
            vSemaphoreDelete(static_cast<SemaphoreHandle_t>(*sem));
            *sem = nullptr;
        }
    }
    heap_caps_free(audio_fifo_);
    audio_fifo_ = nullptr;
    if (render_task_) {
        render_stop_ = true;
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_ready_sem_));
        vTaskDelay(pdMS_TO_TICKS(30));
        render_task_ = nullptr;
    }
    if (frame_ready_sem_) {
        vSemaphoreDelete(static_cast<SemaphoreHandle_t>(frame_ready_sem_));
        frame_ready_sem_ = nullptr;
    }
    if (frame_done_sem_) {
        vSemaphoreDelete(static_cast<SemaphoreHandle_t>(frame_done_sem_));
        frame_done_sem_ = nullptr;
    }
    for (uint8_t*& fb : frame_buf_) {
        heap_caps_free(fb);
        fb = nullptr;
    }
    if (out_fb_) {
        heap_caps_free(out_fb_);
        out_fb_ = nullptr;
    }
    for (uint16_t*& strip : strip_) {
        heap_caps_free(strip);
        strip = nullptr;
    }
}

bool NesRunner::init(hw::AudioOut* audio) {
    audio_ = audio;
    // UI, pads, SD and pacing run here, on Core 1 (AGENTS.md 4.1).
    vTaskPrioritySet(nullptr, kMainPriority);

    for (uint8_t*& fb : frame_buf_) {
        if (fb) {
            continue;
        }
        constexpr size_t kBytes = static_cast<size_t>(kNesWidth) * kNesHeight;
        // Internal SRAM avoids PSRAM contention
        fb = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kBytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (!fb) {
            ESP_LOGW(TAG, "No internal RAM for a 256x240 frame buffer, using PSRAM");
            fb = static_cast<uint8_t*>(heap_caps_aligned_alloc(64, kBytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (!fb) {
            ESP_LOGE(TAG, "Failed to allocate a 256x240 frame buffer");
            return false;
        }
        std::memset(fb, 0x0D, kBytes);
    }
    last_frame_ = frame_buf_[0];

    if (!out_fb_) {
        // Aligned to the L2 cache line, as the DMA copy to the display requires
        out_fb_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(128, static_cast<size_t>(kOutWidth) * kOutHeight * sizeof(uint16_t),
                                    MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!out_fb_) {
            ESP_LOGE(TAG, "Failed to allocate 480x480 RGB565 framebuffer in PSRAM");
            return false;
        }
        std::memset(out_fb_, 0, static_cast<size_t>(kOutWidth) * kOutHeight * sizeof(uint16_t));
    }

    // Detect ST7102 MIPI-DSI direct framebuffer for zero-copy 60fps rendering
    dsi_fb_ = nullptr;
    dsi_rot180_ = false;
    auto* panel = M5.Display.getPanel();
    if (panel && panel->getBus() && panel->getBus()->busType() == lgfx::bus_type_t::bus_dsi) {
        auto* dsi = static_cast<lgfx::Panel_DSI*>(panel);
        void* buf = dsi->config_detail().buffer;
        if (buf && M5.Display.width() == kOutWidth && M5.Display.height() == kOutHeight) {
            dsi_fb_ = static_cast<uint16_t*>(buf);
            uint8_t total_rot = (panel->config().offset_rotation + M5.Display.getRotation()) & 3;
            dsi_rot180_ = (total_rot == 2);
            ESP_LOGI(TAG, "Direct MIPI-DSI framebuffer enabled: ptr=%p, rot180=%d",
                     dsi_fb_, dsi_rot180_ ? 1 : 0);
        }
    }
    need_clear_bars_ = true;

    if (!frame_ready_sem_) {
        frame_ready_sem_ = xSemaphoreCreateBinary();
    }
    if (!frame_done_sem_) {
        frame_done_sem_ = xSemaphoreCreateBinary();
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_done_sem_));
    }

    if (!render_task_) {
        render_stop_ = false;
        BaseType_t rc = xTaskCreatePinnedToCore(
            renderTaskEntry, "nes_render", 6144, this, 5,
            reinterpret_cast<TaskHandle_t*>(&render_task_), 1);
        if (rc != pdPASS) {
            ESP_LOGE(TAG, "Failed to create Core 1 render task");
            return false;
        }
    }

    if (!audio_fifo_) {
        audio_fifo_ = static_cast<AudioFrame*>(
            heap_caps_calloc(kAudioFrames, sizeof(AudioFrame), MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (!audio_fifo_) {
            ESP_LOGE(TAG, "Failed to allocate the audio FIFO");
            return false;
        }
    }
    if (!emu_go_sem_) {
        emu_go_sem_ = xSemaphoreCreateBinary();
        emu_done_sem_ = xSemaphoreCreateBinary();
        if (!emu_go_sem_ || !emu_done_sem_) {
            ESP_LOGE(TAG, "Failed to create the emulation semaphores");
            return false;
        }
    }
    if (!apu_task_ && xTaskCreatePinnedToCore(apuTaskEntry, "nes_apu", 4096, this, kApuPriority,
                                              reinterpret_cast<TaskHandle_t*>(&apu_task_), 1) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create the audio task");
        return false;
    }
    if (!emu_task_ && xTaskCreatePinnedToCore(emuTaskEntry, "nes_emu", kEmuStack, this, kEmuPriority,
                                              reinterpret_cast<TaskHandle_t*>(&emu_task_), 0) != pdPASS) {
        ESP_LOGE(TAG, "Failed to create the emulation task");
        return false;
    }

    coreInit();
    return true;
}

void NesRunner::emuTaskEntry(void* arg) {
    static_cast<NesRunner*>(arg)->emuLoop();
}

void NesRunner::emuLoop() {
    for (;;) {
        xSemaphoreTake(static_cast<SemaphoreHandle_t>(emu_go_sem_), portMAX_DELAY);
        const int ppm = audio_ppm_.load(std::memory_order_relaxed);
        if (ppm != applied_ppm_) {
            coreSetAudioRate(ppm);
            applied_ppm_ = ppm;
        }
        int64_t emu_us = 0;
        int64_t apu_us = 0;
        const size_t samples = coreRunFrame(emu_pad_, emu_us, apu_us);
        emu_us_ = emu_us;
        emu_apu_us_ = apu_us;
        pushAudio(audio_frame_, samples, audio_frame_no_);
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(emu_done_sem_));
    }
}

// nes_emu: never waits. If nes_apu is behind by the whole FIFO, the frame is dropped.
void NesRunner::pushAudio(const int16_t* pcm, size_t count, uint32_t frame_no) {
    if (!count || !audio_) {
        return;
    }
    const uint32_t head = audio_head_.load(std::memory_order_relaxed);
    if (head - audio_tail_.load(std::memory_order_acquire) >= kAudioFrames) {
        audio_drops_.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    AudioFrame& frame = audio_fifo_[head % kAudioFrames];
    count = count > hw::AudioOut::kMaxSamplesPerFrame ? hw::AudioOut::kMaxSamplesPerFrame : count;
    std::memcpy(frame.pcm, pcm, count * sizeof(int16_t));
    frame.count = static_cast<uint16_t>(count);
    frame.frame = frame_no;
    audio_head_.store(head + 1, std::memory_order_release);
    xTaskNotifyGive(static_cast<TaskHandle_t>(apu_task_));
}

void NesRunner::apuTaskEntry(void* arg) {
    static_cast<NesRunner*>(arg)->apuLoop();
}

// nes_apu: hands one frame at a time to the speaker, without ever blocking in submitSamples(),
// and keeps the buffered amount near kAudioTarget by changing the output rate slightly.
// It keeps draining the FIFO while the audio is paused or muted (submitSamples() then drops it).
void NesRunner::apuLoop() {
    int32_t level = kAudioTarget << 8; // smoothed, 1/256 samples
    bool playing = false;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(2));
        int64_t t_work = esp_timer_get_time();
        coreAudioWork();
        audio_synth_us_.fetch_add(static_cast<uint32_t>(esp_timer_get_time() - t_work), std::memory_order_relaxed);
        uint32_t tail = audio_tail_.load(std::memory_order_relaxed);
        size_t queued = M5.Speaker.isPlaying(0);
        for (;;) {
            const uint32_t frames = audio_head_.load(std::memory_order_acquire) - tail;
            // After an underrun, start again with two frames, so that the next one has time to come.
            if (!frames || queued >= 2 || (!queued && frames < 2)) {
                break;
            }
            AudioFrame& frame = audio_fifo_[tail % kAudioFrames];
            t_work = esp_timer_get_time();
            coreAudioMix(frame.pcm, frame.count, frame.frame);
            const int64_t t0 = esp_timer_get_time();
            audio_synth_us_.fetch_add(static_cast<uint32_t>(t0 - t_work), std::memory_order_relaxed);
            audio_->submitSamples(frame.pcm, frame.count);
            audio_submit_us_.fetch_add(static_cast<uint32_t>(esp_timer_get_time() - t0), std::memory_order_relaxed);
            audio_tail_.store(++tail, std::memory_order_release);
            queued = M5.Speaker.isPlaying(0);
        }
        const uint32_t frames = audio_head_.load(std::memory_order_acquire) - tail;
        if (!queued) {
            if (playing && !frames) {
                audio_underruns_.fetch_add(1, std::memory_order_relaxed);
            }
            playing = false;
            continue; // idle, paused or priming: no rate control
        }
        playing = true;
        const int32_t buffered = static_cast<int32_t>((queued + frames) * kFrameSamples);
        level += buffered - (level >> 8); // about 0.5 s time constant at 2 ms per step
        audio_level_.store(level >> 8, std::memory_order_relaxed);
        int32_t ppm = ((kAudioTarget - (level >> 8)) * kMaxPpm) / kFrameSamples;
        ppm = ppm > kMaxPpm ? kMaxPpm : (ppm < -kMaxPpm ? -kMaxPpm : ppm);
        audio_ppm_.store(ppm, std::memory_order_relaxed);
    }
}

bool NesRunner::loadRom(const std::string& rom_path, std::string* err_out) {
    unloadRom();

    size_t rom_bytes = 0;
    BuiltinRomInfo builtin = {};
    if (findBuiltinRom(rom_path.c_str(), &builtin)) {
        if (!builtin.data || builtin.size <= 16 || builtin.size > kMaxRomBytes) {
            if (err_out) *err_out = "Invalid built-in ROM";
            return false;
        }
        rom_buf_ = static_cast<uint8_t*>(
            heap_caps_malloc(builtin.size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!rom_buf_) {
            if (err_out) *err_out = "Out of PSRAM for ROM";
            return false;
        }
        std::memcpy(rom_buf_, builtin.data, builtin.size);
        rom_bytes = builtin.size;
    } else {
        FILE* fp = std::fopen(rom_path.c_str(), "rb");
        if (!fp) {
            if (err_out) *err_out = "Cannot open ROM file";
            return false;
        }

        std::fseek(fp, 0, SEEK_END);
        long fsize = std::ftell(fp);
        std::fseek(fp, 0, SEEK_SET);

        if (fsize <= 16 || static_cast<size_t>(fsize) > kMaxRomBytes) {
            std::fclose(fp);
            if (err_out) *err_out = "Invalid ROM file size";
            return false;
        }

        rom_buf_ = static_cast<uint8_t*>(
            heap_caps_malloc(static_cast<size_t>(fsize), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        if (!rom_buf_) {
            std::fclose(fp);
            if (err_out) *err_out = "Out of PSRAM for ROM";
            return false;
        }

        size_t read_n = std::fread(rom_buf_, 1, static_cast<size_t>(fsize), fp);
        std::fclose(fp);
        if (read_n != static_cast<size_t>(fsize)) {
            heap_caps_free(rom_buf_);
            rom_buf_ = nullptr;
            if (err_out) *err_out = "Failed to read ROM from SD";
            return false;
        }
        rom_bytes = static_cast<size_t>(fsize);

        if (isRomArchive(rom_buf_, rom_bytes)) {
            static const RomAllocator kPsram = {
                [](size_t size) { return heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); },
                [](void* ptr) { heap_caps_free(ptr); },
            };
            uint8_t* rom = nullptr;
            std::string err;
            const int64_t t0 = esp_timer_get_time();
            const bool ok = extractRomArchive(rom_buf_, rom_bytes, kMaxRomBytes, kPsram, &rom, &rom_bytes, &err);
            heap_caps_free(rom_buf_);
            rom_buf_ = rom;
            if (!ok) {
                ESP_LOGW(TAG, "%s: %s", rom_path.c_str(), err.c_str());
                if (err_out) *err_out = err;
                return false;
            }
            ESP_LOGI(TAG, "Unpacked %u bytes in %lld ms", static_cast<unsigned>(rom_bytes),
                     static_cast<long long>((esp_timer_get_time() - t0) / 1000));
        }
    }

    if (rom_bytes <= 16 || std::memcmp(rom_buf_, "NES\x1A", 4) != 0) {
        heap_caps_free(rom_buf_);
        rom_buf_ = nullptr;
        if (err_out) *err_out = "Not a valid iNES (.nes) file";
        return false;
    }

    rom_size_ = rom_bytes;
    rom_path_ = rom_path;
    applied_ppm_ = 0; // a new core starts at the nominal rate; nes_emu is idle here

    if (!coreLoad(err_out)) {
        unloadRom();
        return false;
    }
    loaded_ = true;

    next_frame_us_ = esp_timer_get_time();
    fps_window_start_us_ = next_frame_us_;
    fps_frame_count_ = 0;
    current_fps_ = 60.0f;
    need_clear_bars_ = true;
    prof_emu_us_ = prof_apu_us_ = prof_submit_us_ = prof_wait_us_ = 0;
    prof_c1_busy_us_ = 0;
    prof_c1_dma_us_ = 0;
    prof_frames_ = 0;
    prof_skipped_ = 0;
#if CONFIG_P4X_PERF_LOG
    s_perf_c0.reset();
#endif

    ESP_LOGI(TAG, "Loaded ROM: %s (%u bytes) - starting emulation", rom_path_.c_str(), static_cast<unsigned>(rom_size_));
    return true;
}

void NesRunner::unloadRom() {
    syncRender();
    if (audio_) {
        audio_->pause();
    }
    coreUnload();
    loaded_ = false;
    if (rom_buf_) {
        heap_caps_free(rom_buf_);
        rom_buf_ = nullptr;
    }
    rom_size_ = 0;
    rom_path_.clear();
}

void NesRunner::stepFrame(uint8_t pad_mask) {
    if (!loaded_) {
        return;
    }

    // nes_emu runs one frame on Core 0 and hands the picture to Core 1 and the sound to nes_apu.
    emu_pad_ = pad_mask;
    xSemaphoreGive(static_cast<SemaphoreHandle_t>(emu_go_sem_));
    xSemaphoreTake(static_cast<SemaphoreHandle_t>(emu_done_sem_), portMAX_DELAY);
    const int64_t emu_us = emu_us_;
    const int64_t apu_us = emu_apu_us_;
    const int64_t t2 = esp_timer_get_time();

    prof_emu_us_ += emu_us;
    prof_apu_us_ += apu_us;
    ++prof_frames_;
#if CONFIG_P4X_PERF_LOG
    s_perf_c0.add(static_cast<uint32_t>(emu_us + apu_us));
#endif

    // Pace to 60.0 Hz
    next_frame_us_ += kFramePeriodUs;
    int64_t now_us = t2;
    int64_t rem_us = next_frame_us_ - now_us;
    if (rem_us > 1500) {
        vTaskDelay(pdMS_TO_TICKS(static_cast<uint32_t>(rem_us / 1000)));
    } else if (rem_us < -50000) {
        // Resync after pause or slow SD I/O
        next_frame_us_ = now_us;
    }

    // Update FPS once per second
    ++fps_frame_count_;
    int64_t elapsed = now_us - fps_window_start_us_;
    if (elapsed >= 1000000) {
        current_fps_ = (static_cast<float>(fps_frame_count_) * 1000000.0f) / static_cast<float>(elapsed);
        fps_frame_count_ = 0;
        fps_window_start_us_ = now_us;
    }

#if CONFIG_P4X_PERF_LOG
    if (prof_frames_ >= kPerfWindowFrames) {
        constexpr uint32_t kCaps = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
        prof_submit_us_ = audio_submit_us_.exchange(0, std::memory_order_relaxed);
        prof_synth_us_ = audio_synth_us_.exchange(0, std::memory_order_relaxed);
        ESP_LOGI(TAG, "PERF FPS=%.1f | C0 us: emu=%ld apu=%ld p99=%lu max=%lu submit=%ld wait=%ld | "
                      "C1 us: busy=%ld dma=%ld synth=%ld | skipped=%d/%d | audio level=%ld ppm=%d under=%lu drop=%lu "
                      "ring waits=%lu | "
                      "emu stack free=%u | SRAM free=%u min=%u largest=%u",
                 static_cast<double>(current_fps_),
                 static_cast<long>(prof_emu_us_ / prof_frames_),
                 static_cast<long>(prof_apu_us_ / prof_frames_),
                 static_cast<unsigned long>(s_perf_c0.percentileUs(99)),
                 static_cast<unsigned long>(s_perf_c0.maxUs()),
                 static_cast<long>(prof_submit_us_ / prof_frames_),
                 static_cast<long>(prof_wait_us_ / prof_frames_),
                 static_cast<long>(prof_c1_busy_us_ / prof_frames_),
                 static_cast<long>(prof_c1_dma_us_ / prof_frames_),
                 static_cast<long>(prof_synth_us_ / prof_frames_),
                 prof_skipped_, prof_frames_,
                 static_cast<long>(audio_level_.load(std::memory_order_relaxed)),
                 audio_ppm_.load(std::memory_order_relaxed),
                 static_cast<unsigned long>(audio_underruns_.exchange(0, std::memory_order_relaxed)),
                 static_cast<unsigned long>(audio_drops_.exchange(0, std::memory_order_relaxed)),
                 static_cast<unsigned long>(coreRingWaits()),
                 static_cast<unsigned>(uxTaskGetStackHighWaterMark(static_cast<TaskHandle_t>(emu_task_))),
                 static_cast<unsigned>(heap_caps_get_free_size(kCaps)),
                 static_cast<unsigned>(heap_caps_get_minimum_free_size(kCaps)),
                 static_cast<unsigned>(heap_caps_get_largest_free_block(kCaps)));
        prof_emu_us_ = prof_apu_us_ = prof_submit_us_ = prof_wait_us_ = 0;
        prof_c1_busy_us_ = 0;
        prof_c1_dma_us_ = 0;
        prof_frames_ = 0;
        prof_skipped_ = 0;
        s_perf_c0.reset();
    }
#endif
}

void NesRunner::softReset() {
    if (!loaded_) {
        return;
    }
    syncRender();
    coreReset();
    next_frame_us_ = esp_timer_get_time();
}

bool NesRunner::saveState(int slot) {
    if (!loaded_ || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    syncRender();
    hw::BoardP4X::ensureAppDirs();
    const bool ok = coreSaveState(slot);
    next_frame_us_ = esp_timer_get_time();
    return ok;
}

bool NesRunner::loadState(int slot) {
    if (!loaded_ || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    syncRender();
    const bool ok = coreLoadState(slot);
    next_frame_us_ = esp_timer_get_time();
    return ok;
}

std::string NesRunner::statePath(int slot) const {
    char ext[8];
    std::snprintf(ext, sizeof(ext), ".ss%d", slot);
    return buildAuxPath(rom_path_, ext);
}

bool NesRunner::hasState(int slot) const {
    if (rom_path_.empty() || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    const std::string path = statePath(slot);
    struct stat st {};
    return (stat(path.c_str(), &st) == 0 && st.st_size > 0);
}

void NesRunner::setScaleMode(ScaleMode mode, bool virtual_pad_active) {
    syncRender();
    scaler_.setScaleMode(mode, virtual_pad_active);
    overlay_pad_ = virtual_pad_active;
    need_clear_bars_ = true;
}

const uint16_t* NesRunner::snapshotFramebuffer() {
    syncRender();
    if (last_frame_ && out_fb_) {
        scaler_.scaleFrame(last_frame_, kNesWidth, out_fb_, false, true);
        need_clear_bars_ = true;
    }
    return out_fb_;
}

void NesRunner::setOverlayCallback(OverlayDrawFn fn) {
    syncRender();
    overlay_fn_ = std::move(fn);
}

void NesRunner::syncRender() {
    if (!frame_done_sem_) {
        return;
    }
    // Wait until Core 1 is idle, then immediately release so next frame can run
    if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(frame_done_sem_), pdMS_TO_TICKS(100)) == pdTRUE) {
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_done_sem_));
    }
}

void NesRunner::renderTaskEntry(void* arg) {
    static_cast<NesRunner*>(arg)->renderLoop();
    vTaskDelete(nullptr);
}

static bool IRAM_ATTR onBlitDone(async_memcpy_handle_t, async_memcpy_event_t*, void* sem) {
    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(static_cast<SemaphoreHandle_t>(sem), &woken);
    return woken == pdTRUE;
}

// Runs in the render task, so that the DMA interrupt is placed on Core 1.
void NesRunner::initBlitDma() {
    if (!dsi_fb_ || blit_dma_) {
        return;
    }
    if (!blit_done_sem_) {
        blit_done_sem_ = xSemaphoreCreateBinary();
    }
    async_memcpy_config_t cfg = {};  // ASYNC_MEMCPY_DEFAULT_CONFIG() leaves fields out (warning)
    cfg.backlog = 1;
    cfg.dma_burst_size = 64;
    async_memcpy_handle_t handle = nullptr;
    esp_err_t rc = blit_done_sem_ ? esp_async_memcpy_install_gdma_axi(&cfg, &handle) : ESP_ERR_NO_MEM;
    if (rc != ESP_OK) {
        ESP_LOGW(TAG, "Display DMA unavailable (%s), copying with the CPU", esp_err_to_name(rc));
        return;
    }
    blit_dma_ = handle;
    for (uint16_t*& strip : strip_) {
        if (!strip) {
            strip = static_cast<uint16_t*>(heap_caps_aligned_alloc(
                128, static_cast<size_t>(kStripRows) * kOutWidth * sizeof(uint16_t),
                MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA | MALLOC_CAP_8BIT));
        }
    }
    if (!strip_[0] || !strip_[1]) {
        ESP_LOGW(TAG, "No internal RAM for the display strips, drawing into PSRAM");
    }
}

// Starts a DMA copy of whole rows into the panel buffer. Returns false if the DMA is not used;
// then the caller copies with the CPU. Both addresses and the size must be multiples of two rows,
// which keeps them aligned to the cache line.
bool NesRunner::startBlit(uint16_t* dst, const uint16_t* src, size_t bytes) {
    if (!blit_dma_) {
        return false;
    }
    // The driver writes back the source and invalidates the destination cache lines.
    const esp_err_t rc = esp_async_memcpy(static_cast<async_memcpy_handle_t>(blit_dma_), dst,
                                          const_cast<uint16_t*>(src), bytes, onBlitDone, blit_done_sem_);
    if (rc == ESP_OK) {
        blit_dst_ = dst;
        blit_src_ = src;
        blit_bytes_ = bytes;
        return true;
    }
    ESP_LOGE(TAG, "Display DMA failed (%s), copying with the CPU from now on", esp_err_to_name(rc));
    blit_dma_ = nullptr;
    return false;
}

// Waits for the copy started by startBlit(). Core 1 is free for other tasks meanwhile.
void NesRunner::waitBlit() {
    if (!blit_bytes_) {
        return;
    }
    const int64_t t0 = esp_timer_get_time();
    const bool done = xSemaphoreTake(static_cast<SemaphoreHandle_t>(blit_done_sem_), pdMS_TO_TICKS(100)) == pdTRUE;
    prof_c1_dma_us_ += (esp_timer_get_time() - t0);
    if (!done) {
        ESP_LOGE(TAG, "Display DMA timed out, copying with the CPU from now on");
        blit_dma_ = nullptr;
        copyRows(blit_dst_, blit_src_, blit_bytes_);
    }
    blit_bytes_ = 0;
}

void NesRunner::copyRows(uint16_t* dst, const uint16_t* src, size_t bytes) {
    std::memcpy(dst, src, bytes);
    // Write the rows back from the cache, for the display DMA.
    esp_cache_msync(dst, bytes, ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
}

// Draws rows row_begin to row_end - 1 (even numbers) of the picture into the panel buffer. The rows
// are scaled into two small strips in internal RAM and copied by the DMA, one strip while the
// other is filled. Scaling straight into the panel buffer would write 460 KB per frame to PSRAM
// through the L2 cache that Core 0 shares, which made heavy frames on Core 0 up to 2 ms longer.
void NesRunner::drawRows(const uint8_t* src, bool clear_bars, int row_begin, int row_end) {
    if (row_begin >= row_end) {
        return;
    }
    if (!blit_dma_ || !strip_[0] || !strip_[1]) {
        scaler_.scaleRows(src, kNesWidth, dsi_fb_, dsi_rot180_, clear_bars, row_begin, row_end);
        esp_cache_msync(dsi_fb_ + static_cast<size_t>(row_begin) * kOutWidth,
                        static_cast<size_t>(row_end - row_begin) * kOutWidth * sizeof(uint16_t),
                        ESP_CACHE_MSYNC_FLAG_DIR_C2M | ESP_CACHE_MSYNC_FLAG_UNALIGNED);
        return;
    }
    int k = 0;
    for (int y = row_begin; y < row_end; y += kStripRows) {
        const int end = (y + kStripRows < row_end) ? y + kStripRows : row_end;
        // The strip is not the panel buffer, so the bars are always written.
        scaler_.scaleRows(src, kNesWidth, strip_[k], dsi_rot180_, true, y, end, y);
        waitBlit();
        uint16_t* dst = dsi_fb_ + static_cast<size_t>(y) * kOutWidth;
        const size_t bytes = static_cast<size_t>(end - y) * kOutWidth * sizeof(uint16_t);
        if (!startBlit(dst, strip_[k], bytes)) {
            copyRows(dst, strip_[k], bytes);
        }
        k ^= 1;
    }
    waitBlit();
}

// Copies rows row_begin to row_end - 1 (even numbers) of the finished frame from out_fb_ to the
// panel buffer.
void NesRunner::blitToDisplay(int row_begin, int row_end) {
    uint16_t* dst = dsi_fb_ + static_cast<size_t>(row_begin) * kOutWidth;
    const uint16_t* src = out_fb_ + static_cast<size_t>(row_begin) * kOutWidth;
    const size_t bytes = static_cast<size_t>(row_end - row_begin) * kOutWidth * sizeof(uint16_t);
    if (startBlit(dst, src, bytes)) {
        waitBlit();
    } else {
        copyRows(dst, src, bytes);
    }
}

// Rows where VirtualPad::drawOverlay() (main/ui/virtual_pad.cpp) may draw, before the 180-degree
// rotation: the screenshot badge (y 6-29) and the FPS counter (y 6-27); with the touch pad also the
// MENU pill (y 4-45) and the pad (A button from y 252, SELECT and START to y 473). Even numbers.
// Only these rows are composed in out_fb_ and copied; the others are drawn by drawRows(). Keep these numbers in step with virtual_pad.cpp, or parts of the overlay are not shown.
int NesRunner::overlayRows(int ranges[2][2]) const {
    constexpr int kTopRows = 36;
    constexpr int kPadTopRows = 52;
    constexpr int kPadFirstRow = 244;
    int n = 0;
    ranges[n][0] = 0;
    ranges[n][1] = overlay_pad_ ? kPadTopRows : kTopRows;
    ++n;
    if (overlay_pad_) {
        ranges[n][0] = kPadFirstRow;
        ranges[n][1] = kOutHeight;
        ++n;
    }
    if (dsi_rot180_) {
        int flipped[2][2];
        for (int i = 0; i < n; ++i) {
            flipped[n - 1 - i][0] = kOutHeight - ranges[i][1];
            flipped[n - 1 - i][1] = kOutHeight - ranges[i][0];
        }
        std::memcpy(ranges, flipped, sizeof(flipped));
    }
    return n;
}

void NesRunner::renderLoop() {
    initBlitDma();
    while (!render_stop_) {
        if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(frame_ready_sem_), pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (render_stop_) {
            break;
        }

        const uint8_t* src = pending_src_;
        if (src) {
            bool clear_bars = need_clear_bars_;
            need_clear_bars_ = false;
            const int64_t dma_before = prof_c1_dma_us_;
            const int64_t ts0 = esp_timer_get_time();

            if (dsi_fb_) {
                if (overlay_fn_ && out_fb_) {
                    // Rows under the overlay are composed off screen in out_fb_ and then copied, so the
                    // live MIPI-DSI scanout never sees them without it (no pad flicker). The other rows
                    // are drawn by drawRows(): copying the whole frame slowed down Core 0.
                    int rows[2][2];
                    const int n = overlayRows(rows);
                    int y = 0;
                    for (int i = 0; i <= n; ++i) {
                        drawRows(src, clear_bars, y, i < n ? rows[i][0] : kOutHeight);
                        y = i < n ? rows[i][1] : kOutHeight;
                    }
                    for (int i = 0; i < n; ++i) {
                        scaler_.scaleRows(src, kNesWidth, out_fb_, dsi_rot180_, clear_bars, rows[i][0], rows[i][1]);
                    }
                    overlay_fn_(out_fb_, kOutWidth, kOutHeight, current_fps_, dsi_rot180_);
                    for (int i = 0; i < n; ++i) {
                        blitToDisplay(rows[i][0], rows[i][1]);
                    }
                } else {
                    // Zero-copy direct render into ST7102 MIPI-DSI rgb565_nonswapped framebuffer
                    scaler_.scaleFrame(src, kNesWidth, dsi_fb_, dsi_rot180_, clear_bars);
                    if (overlay_fn_) {
                        overlay_fn_(dsi_fb_, kOutWidth, kOutHeight, current_fps_, dsi_rot180_);
                    }
                    // Single cache write-back flush to PSRAM for DPI DMA scanout
                    M5.Display.display(0, 0, kOutWidth, kOutHeight);
                }
            } else if (out_fb_) {
                scaler_.scaleFrame(src, kNesWidth, out_fb_, false, clear_bars);
                if (overlay_fn_) {
                    overlay_fn_(out_fb_, kOutWidth, kOutHeight, current_fps_, false);
                }
                // Explicit rgb565_t prevents byte-swapping on nonswapped panels
                M5.Display.pushImage(0, 0, kOutWidth, kOutHeight,
                                     reinterpret_cast<const lgfx::rgb565_t*>(out_fb_));
            }
            prof_c1_busy_us_ += (esp_timer_get_time() - ts0) - (prof_c1_dma_us_ - dma_before);
        }

        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_done_sem_));
    }
}

} // namespace emu
