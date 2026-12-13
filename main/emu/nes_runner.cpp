#include "nes_runner.hpp"

#include "builtin_roms.hpp"
#include "hw/board_p4x.hpp"
#include "nes_osd.hpp"

#include <M5Unified.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
#include <cstdio>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <sys/stat.h>

extern "C" {
#include <event.h>
#include <log.h>
#include <nes.h>
#include <nes_apu.h>
#include <nes_ppu.h>
#include <nesstate.h>
#include <nofrendo.h>
#include <osd.h>
#include <vid_drv.h>
}

namespace emu {

namespace {
const char* TAG = "nes_runner";
constexpr size_t kMaxRomBytes = 8 * 1024 * 1024; // 8 MiB max ROM in 32 MiB PSRAM
constexpr int64_t kFramePeriodUs = 16667;        // 60.0 Hz NTSC
} // namespace

NesRunner::NesRunner() = default;

NesRunner::~NesRunner() {
    unloadRom();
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
    if (src_copy_fb_) {
        heap_caps_free(src_copy_fb_);
        src_copy_fb_ = nullptr;
    }
    if (out_fb_) {
        heap_caps_free(out_fb_);
        out_fb_ = nullptr;
    }
}

bool NesRunner::init(hw::AudioOut* audio) {
    audio_ = audio;

    if (!src_copy_fb_) {
        // Place 60 KiB 8-bit frame snapshot in fast internal SRAM to avoid PSRAM contention
        src_copy_fb_ = static_cast<uint8_t*>(
            heap_caps_aligned_alloc(64, static_cast<size_t>(kNesWidth) * kNesHeight,
                                    MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        if (!src_copy_fb_) {
            src_copy_fb_ = static_cast<uint8_t*>(
                heap_caps_aligned_alloc(64, static_cast<size_t>(kNesWidth) * kNesHeight,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (!src_copy_fb_) {
            ESP_LOGE(TAG, "Failed to allocate 256x240 snapshot buffer");
            return false;
        }
        std::memset(src_copy_fb_, 0, static_cast<size_t>(kNesWidth) * kNesHeight);
    }

    if (!out_fb_) {
        out_fb_ = static_cast<uint16_t*>(
            heap_caps_aligned_alloc(64, static_cast<size_t>(kOutWidth) * kOutHeight * sizeof(uint16_t),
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

    OsdHooks hooks = {};
    hooks.on_frame = &NesRunner::onFrameReady;
    hooks.on_palette = &NesRunner::onPaletteUpdate;
    hooks.user_ctx = this;
    osdSetHooks(hooks);

    return true;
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
    }

    if (std::memcmp(rom_buf_, "NES\x1A", 4) != 0) {
        heap_caps_free(rom_buf_);
        rom_buf_ = nullptr;
        if (err_out) *err_out = "Not a valid iNES (.nes) file";
        return false;
    }

    rom_size_ = rom_bytes;
    rom_path_ = rom_path;
    osdSetRomBuffer(rom_buf_, rom_size_, rom_path_);

    // Initialize Nofrendo subsystems
    log_init();
    event_init();
    event_set_system(system_nes);
    osd_init();

    vidinfo_t vinfo = {};
    osd_getvideoinfo(&vinfo);
    if (vid_init(vinfo.default_width, vinfo.default_height, vinfo.driver) != 0) {
        ESP_LOGE(TAG, "vid_init failed");
        if (err_out) *err_out = "Video driver init failed";
        unloadRom();
        return false;
    }
    if (vid_setmode(kNesWidth, kNesHeight) != 0) {
        ESP_LOGE(TAG, "vid_setmode(%d, %d) failed", kNesWidth, kNesHeight);
        if (err_out) *err_out = "Video mode init failed";
        unloadRom();
        return false;
    }

    nes_ = nes_create();
    if (!nes_) {
        if (err_out) *err_out = "nes_create() failed";
        unloadRom();
        return false;
    }

    if (nes_insertcart(rom_path_.c_str(), nes_) != 0) {
        // nes_insertcart destroys nes_ on failure
        nes_ = nullptr;
        ESP_LOGE(TAG, "nes_insertcart failed for %s", rom_path_.c_str());
        if (err_out) *err_out = "Unsupported mapper or corrupt ROM";
        unloadRom();
        return false;
    }

    nes_prepare_emulation();
    nes_set_default_palette();

    next_frame_us_ = esp_timer_get_time();
    fps_window_start_us_ = next_frame_us_;
    fps_frame_count_ = 0;
    current_fps_ = 60.0f;
    odd_frame_ = false;
    need_clear_bars_ = true;
    prof_emu_us_ = prof_apu_us_ = prof_wait_us_ = 0;
    prof_scale_us_ = 0;
    prof_disp_us_ = 0;
    prof_frames_ = 0;

    ESP_LOGI(TAG, "Loaded ROM: %s (%u bytes) - starting emulation", rom_path_.c_str(), static_cast<unsigned>(rom_size_));
    return true;
}

void NesRunner::unloadRom() {
    syncRender();
    if (audio_) {
        audio_->pause();
    }
    if (nes_) {
        nes_destroy(&nes_);
        nes_ = nullptr;
    }
    vid_shutdown();
    osd_shutdown();
    if (rom_buf_) {
        heap_caps_free(rom_buf_);
        rom_buf_ = nullptr;
    }
    rom_size_ = 0;
    rom_path_.clear();
}

void NesRunner::stepFrame(uint8_t pad_mask) {
    if (!nes_) {
        return;
    }

    osdSetPadMask(pad_mask);

    // Run 1 NES frame (262 scanlines) on Core 0
    int64_t t0 = esp_timer_get_time();
    nes_step_frame(true);
    int64_t t1 = esp_timer_get_time();

    // Generate 1 frame of APU audio (22050 / 60 = 367.5 samples -> alternate 368 / 367)
    if (audio_) {
        const int samples = odd_frame_ ? 367 : 368;
        odd_frame_ = !odd_frame_;
        nes_process_audio(audio_frame_, samples);
        audio_->submitSamples(audio_frame_, static_cast<size_t>(samples));
    }
    int64_t t2 = esp_timer_get_time();

    prof_emu_us_ += (t1 - t0);
    prof_apu_us_ += (t2 - t1);
    ++prof_frames_;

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
        if (prof_frames_ > 0) {
            ESP_LOGD(TAG, "PERF FPS=%.1f | C0: emu=%ldus apu=%ldus wait=%ldus | C1: scale=%ldus disp=%ldus",
                     static_cast<double>(current_fps_),
                     static_cast<long>(prof_emu_us_ / prof_frames_),
                     static_cast<long>(prof_apu_us_ / prof_frames_),
                     static_cast<long>(prof_wait_us_ / prof_frames_),
                     static_cast<long>(prof_scale_us_ / prof_frames_),
                     static_cast<long>(prof_disp_us_ / prof_frames_));
            prof_emu_us_ = prof_apu_us_ = prof_wait_us_ = 0;
            prof_scale_us_ = 0;
            prof_disp_us_ = 0;
            prof_frames_ = 0;
        }
    }
}

void NesRunner::softReset() {
    if (!nes_) {
        return;
    }
    syncRender();
    nes_reset(SOFT_RESET);
    next_frame_us_ = esp_timer_get_time();
}

bool NesRunner::saveState(int slot) {
    if (!nes_ || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    syncRender();
    hw::BoardP4X::ensureAppDirs();
    state_setslot(slot);
    int rc = state_save();
    next_frame_us_ = esp_timer_get_time();
    return (rc == 0);
}

bool NesRunner::loadState(int slot) {
    if (!nes_ || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    syncRender();
    state_setslot(slot);
    int rc = state_load();
    next_frame_us_ = esp_timer_get_time();
    return (rc == 0);
}

bool NesRunner::hasState(int slot) const {
    if (rom_path_.empty() || slot < 0 || slot >= kStateSlots) {
        return false;
    }
    char ext[8];
    std::snprintf(ext, sizeof(ext), ".ss%d", slot);
    std::string path = osdBuildAuxPath(rom_path_, ext);
    struct stat st {};
    return (stat(path.c_str(), &st) == 0 && st.st_size > 0);
}

void NesRunner::setScaleMode(ScaleMode mode, bool virtual_pad_active) {
    syncRender();
    scaler_.setScaleMode(mode, virtual_pad_active);
    need_clear_bars_ = true;
}

const uint16_t* NesRunner::snapshotFramebuffer() {
    syncRender();
    if (src_copy_fb_ && out_fb_) {
        scaler_.scaleFrame(src_copy_fb_, kNesWidth, out_fb_, false, true);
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

void NesRunner::onFrameReady(const uint8_t* frame_data, int pitch, void* user_ctx) {
    auto* self = static_cast<NesRunner*>(user_ctx);
    if (!self || !self->frame_done_sem_ || !self->frame_ready_sem_ || !self->src_copy_fb_) {
        return;
    }
    // Wait for previous frame transfer to complete, copy 256x240 lines to internal SRAM, then signal Core 1
    int64_t tw0 = esp_timer_get_time();
    if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(self->frame_done_sem_), pdMS_TO_TICKS(30)) == pdTRUE) {
        int64_t tw1 = esp_timer_get_time();
        self->prof_wait_us_ += (tw1 - tw0);
        for (int y = 0; y < kNesHeight; ++y) {
            std::memcpy(self->src_copy_fb_ + y * kNesWidth, frame_data + y * pitch, kNesWidth);
        }
        self->pending_src_ = self->src_copy_fb_;
        self->pending_pitch_ = kNesWidth;
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(self->frame_ready_sem_));
    }
}

void NesRunner::onPaletteUpdate(const uint8_t* rgb888, int count, void* user_ctx) {
    auto* self = static_cast<NesRunner*>(user_ctx);
    if (self) {
        self->scaler_.setPaletteRgb888(rgb888, count);
    }
}

void NesRunner::renderTaskEntry(void* arg) {
    static_cast<NesRunner*>(arg)->renderLoop();
    vTaskDelete(nullptr);
}

void NesRunner::renderLoop() {
    while (!render_stop_) {
        if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(frame_ready_sem_), pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (render_stop_) {
            break;
        }

        const uint8_t* src = pending_src_;
        const int pitch = pending_pitch_;
        if (src) {
            bool clear_bars = need_clear_bars_;
            need_clear_bars_ = false;
            int64_t ts0 = esp_timer_get_time();

            if (dsi_fb_) {
                if (overlay_fn_ && out_fb_) {
                    // Composite NES frame + overlay offscreen in out_fb_, then blit once to dsi_fb_
                    // so the live MIPI-DSI scanout never sees an un-overlaid frame (eliminates pad flicker).
                    scaler_.scaleFrame(src, pitch, out_fb_, dsi_rot180_, clear_bars);
                    overlay_fn_(out_fb_, kOutWidth, kOutHeight, current_fps_, dsi_rot180_);
                    std::memcpy(dsi_fb_, out_fb_,
                                static_cast<size_t>(kOutWidth) * kOutHeight * sizeof(uint16_t));
                } else {
                    // Zero-copy direct render into ST7102 MIPI-DSI rgb565_nonswapped framebuffer
                    scaler_.scaleFrame(src, pitch, dsi_fb_, dsi_rot180_, clear_bars);
                    if (overlay_fn_) {
                        overlay_fn_(dsi_fb_, kOutWidth, kOutHeight, current_fps_, dsi_rot180_);
                    }
                }
                int64_t ts1 = esp_timer_get_time();
                // Single cache write-back flush to PSRAM for DPI DMA scanout
                M5.Display.display(0, 0, kOutWidth, kOutHeight);
                int64_t ts2 = esp_timer_get_time();
                prof_scale_us_ += (ts1 - ts0);
                prof_disp_us_ += (ts2 - ts1);
            } else if (out_fb_) {
                scaler_.scaleFrame(src, pitch, out_fb_, false, clear_bars);
                if (overlay_fn_) {
                    overlay_fn_(out_fb_, kOutWidth, kOutHeight, current_fps_, false);
                }
                int64_t ts1 = esp_timer_get_time();
                // Explicit rgb565_t prevents byte-swapping on nonswapped panels
                M5.Display.pushImage(0, 0, kOutWidth, kOutHeight,
                                     reinterpret_cast<const lgfx::rgb565_t*>(out_fb_));
                int64_t ts2 = esp_timer_get_time();
                prof_scale_us_ += (ts1 - ts0);
                prof_disp_us_ += (ts2 - ts1);
            }
        }

        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_done_sem_));
    }
}

} // namespace emu
