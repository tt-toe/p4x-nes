#include "emu/nes_runner.hpp"
#include "hw/audio_out.hpp"
#include "hw/board_p4x.hpp"
#include "hw/faces_gb.hpp"
#include "hw/usb_gamepad.hpp"
#include "ui/app_config.hpp"
#include "ui/pause_menu.hpp"
#include "ui/rom_browser.hpp"
#include "ui/virtual_pad.hpp"

#include <M5Unified.h>
#include <atomic>
#include <esp_log.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <string>

namespace {

const char* TAG = "p4x_nes";
constexpr const char* kConfigPath = "/sdcard/.p4x-nes/config.ini";

enum class AppState : uint8_t {
    kBrowser = 0,
    kPlaying,
    kPauseMenu,
};

uint32_t nowMs() {
    return static_cast<uint32_t>(esp_timer_get_time() / 1000);
}

int readDirectTouchPoints(ui::TouchPoint* out, int max_points, bool prev_any_pressed) {
    lgfx::touch_point_t raw[5];
    int req = (max_points > 5) ? 5 : max_points;
    int count = static_cast<int>(M5.Display.getTouch(raw, static_cast<uint_fast8_t>(req)));
    for (int i = 0; i < count; ++i) {
        out[i].x = raw[i].x;
        out[i].y = raw[i].y;
        out[i].pressed = true;
        out[i].just_pressed = !prev_any_pressed;
    }
    return count;
}

} // namespace

extern "C" void app_main(void) {
    ESP_LOGI(TAG, "Starting P4X NES Emulator");

    hw::BoardP4X::init();

    ui::AppConfig cfg;
    if (hw::BoardP4X::isSdMounted()) {
        cfg.load(kConfigPath);
    }

    hw::BoardP4X::setBrightness(cfg.brightness);

    hw::AudioOut audio;
    audio.init(cfg.volume);

    hw::FacesGameboy gb;
    gb.init(cfg.faces_bottom);

    hw::UsbGamepad usb_pad;
    usb_pad.init();

    emu::NesRunner runner;
    if (!runner.init(&audio)) {
        ESP_LOGE(TAG, "NesRunner init failed");
        return;
    }

    std::atomic<uint8_t> overlay_pad_mask{0};
    std::atomic<bool> overlay_draw_pad{cfg.virtual_pad};
    std::atomic<bool> overlay_draw_fps{cfg.show_fps};
    std::atomic<int> overlay_ss_badge{0};

    runner.setScaleMode(cfg.scale_mode, cfg.virtual_pad);
    runner.setShowFps(cfg.show_fps);
    runner.setOverlayCallback([&](uint16_t* fb, int w, int h, float fps, bool rot180) {
        ui::VirtualPad::drawOverlay(fb, w, h,
                                    overlay_draw_pad.load(std::memory_order_relaxed),
                                    overlay_pad_mask.load(std::memory_order_relaxed),
                                    overlay_draw_fps.load(std::memory_order_relaxed),
                                    fps, rot180,
                                    overlay_ss_badge.load(std::memory_order_relaxed));
    });

    ui::RomBrowser browser;
    browser.init(hw::kSdMountPoint, cfg.last_dir);

    ui::VirtualPad vpad;
    ui::PauseMenu pause_menu;

    AppState state = AppState::kBrowser;
    std::string browser_error;
    uint32_t browser_error_until_ms = 0;
    uint32_t combo_hold_start_ms = 0;
    uint32_t screenshot_due_ms = 0;
    uint32_t screenshot_toast_until_ms = 0;

    bool prev_gb_connected = gb.isConnected();
    bool prev_usb_connected = usb_pad.isConnected();
    uint32_t play_frame_idx = 0;
    bool prev_play_touch = false;
    ui::VirtualPadResult last_vpad_res = {};

    while (true) {
        const uint32_t t_ms = nowMs();
        if (state != AppState::kPlaying) {
            M5.update();
            prev_play_touch = false;
        } else {
            // When virtual pad is ON, read CST3530 directly every frame (60Hz) via
            // M5.Display.getTouch() so releases are detected with zero lag and no
            // M5.Touch flick/hold state retention or I2C event backlog.
            // When virtual pad is OFF, poll at 15Hz just to detect a menu-open tap.
            if (cfg.virtual_pad || (play_frame_idx % 4u) == 0) {
                ui::TouchPoint pts[5];
                int pt_count = readDirectTouchPoints(pts, 5, prev_play_touch);
                prev_play_touch = (pt_count > 0);
                last_vpad_res = vpad.update(pts, pt_count, cfg.virtual_pad);
            } else {
                last_vpad_res.open_menu_requested = false;
            }
            ++play_frame_idx;
        }
        gb.poll(t_ms);
        usb_pad.update(t_ms);

        hw::PadInput combined_hw_pad = {
            static_cast<uint8_t>(gb.pressed() | usb_pad.pressed()),
            static_cast<uint8_t>(gb.justPressed() | usb_pad.justPressed()),
            static_cast<uint8_t>(gb.repeated() | usb_pad.repeated()),
        };

        if (gb.isConnected() != prev_gb_connected || usb_pad.isConnected() != prev_usb_connected) {
            prev_gb_connected = gb.isConnected();
            prev_usb_connected = usb_pad.isConnected();
            browser.markDirty();
        }

        // Global 5-second screenshot timer: works in ANY state (Playing, Pause Menu, or ROM Browser)
        if (screenshot_due_ms != 0) {
            int32_t rem_ms = static_cast<int32_t>(screenshot_due_ms - t_ms);
            if (rem_ms > 150) {
                int sec = static_cast<int>((rem_ms + 999) / 1000);
                if (sec > 5) sec = 5;
                overlay_ss_badge.store(sec, std::memory_order_relaxed);
            } else if (rem_ms > 0) {
                // Hide countdown badge right before shutter fires so it won't appear in the saved BMP
                overlay_ss_badge.store(0, std::memory_order_relaxed);
            } else {
                screenshot_due_ms = 0;
                overlay_ss_badge.store(0, std::memory_order_relaxed);
                if (state == AppState::kPlaying) {
                    audio.pause();
                    runner.syncRender();
                }
                std::string saved_path;
                bool ok = hw::BoardP4X::captureDisplayBmp(&saved_path);
                if (state == AppState::kPlaying) {
                    audio.resume();
                    overlay_ss_badge.store(ok ? -1 : -2, std::memory_order_relaxed);
                    screenshot_toast_until_ms = nowMs() + 1500;
                } else if (state == AppState::kPauseMenu) {
                    if (ok) {
                        size_t slash = saved_path.find_last_of('/');
                        std::string fname = (slash != std::string::npos) ? saved_path.substr(slash + 1) : saved_path;
                        pause_menu.showToast("Saved " + fname);
                    } else {
                        pause_menu.showToast("Screenshot Failed");
                    }
                } else if (state == AppState::kBrowser) {
                    browser_error = ok ? "Screenshot saved!" : "Screenshot failed";
                    browser_error_until_ms = nowMs() + 1800;
                    browser.markDirty();
                }
            }
        } else if (screenshot_toast_until_ms != 0 &&
                   static_cast<int32_t>(t_ms - screenshot_toast_until_ms) >= 0) {
            screenshot_toast_until_ms = 0;
            overlay_ss_badge.store(0, std::memory_order_relaxed);
        }

        if (state == AppState::kBrowser) {
            if (!browser_error.empty() && static_cast<int32_t>(t_ms - browser_error_until_ms) >= 0) {
                browser_error.clear();
            }

            ui::BrowserAction act = browser.update(combined_hw_pad);
            if (act.cycle_faces_bottom) {
                int next = (static_cast<int>(cfg.faces_bottom) + 1) % 3;
                cfg.faces_bottom = static_cast<hw::FacesBottomType>(next);
                gb.setBottomType(cfg.faces_bottom);
                if (hw::BoardP4X::isSdMounted()) {
                    cfg.save(kConfigPath);
                }
                browser.markDirty();
            }
            if (act.launch_rom) {
                std::string err;
                if (runner.loadRom(act.rom_path, &err)) {
                    cfg.last_dir = browser.currentDir();
                    cfg.save(kConfigPath);
                    overlay_draw_pad.store(cfg.virtual_pad, std::memory_order_relaxed);
                    overlay_draw_fps.store(cfg.show_fps, std::memory_order_relaxed);
                    audio.resume();
                    combo_hold_start_ms = 0;
                    state = AppState::kPlaying;
                    continue;
                } else {
                    browser_error = err.empty() ? "Failed to load ROM" : err;
                    browser_error_until_ms = t_ms + 2500;
                }
            }

            browser.render(gb.isConnected(), hw::facesBottomName(cfg.faces_bottom),
                           usb_pad.isConnected(), browser_error);
            vTaskDelay(pdMS_TO_TICKS(16));
        } else if (state == AppState::kPlaying) {
            const ui::VirtualPadResult& vres = last_vpad_res;

            uint8_t combined_pad = static_cast<uint8_t>(combined_hw_pad.pressed | vres.pad_mask);
            overlay_pad_mask.store(combined_pad, std::memory_order_relaxed);

            // Allow SELECT + START hold (700ms) on Faces Gameboy or USB gamepad as menu trigger
            bool combo_held = ((combined_hw_pad.pressed & (hw::kBtnSelect | hw::kBtnStart)) ==
                               (hw::kBtnSelect | hw::kBtnStart));
            bool combo_trigger = false;
            if (combo_held) {
                if (combo_hold_start_ms == 0) {
                    combo_hold_start_ms = t_ms;
                } else if (t_ms - combo_hold_start_ms >= 700) {
                    combo_trigger = true;
                    combo_hold_start_ms = 0;
                }
            } else {
                combo_hold_start_ms = 0;
            }

            if (vres.open_menu_requested || combo_trigger) {
                audio.pause();
                pause_menu.open(runner.snapshotFramebuffer());
                state = AppState::kPauseMenu;
                continue;
            }

            runner.stepFrame(combined_pad);
        } else if (state == AppState::kPauseMenu) {
            ui::PauseMenuResult mres = pause_menu.update(combined_hw_pad, runner, audio, cfg);
            overlay_draw_pad.store(cfg.virtual_pad, std::memory_order_relaxed);
            overlay_draw_fps.store(cfg.show_fps, std::memory_order_relaxed);

            if (mres == ui::PauseMenuResult::kResume ||
                mres == ui::PauseMenuResult::kScheduleScreenshot) {
                cfg.save(kConfigPath);
                if (mres == ui::PauseMenuResult::kScheduleScreenshot) {
                    screenshot_due_ms = nowMs() + 5000;
                    screenshot_toast_until_ms = 0;
                    overlay_ss_badge.store(5, std::memory_order_relaxed);
                }
                audio.resume();
                state = AppState::kPlaying;
                continue;
            }
            if (mres == ui::PauseMenuResult::kExitToBrowser) {
                cfg.save(kConfigPath);
                runner.unloadRom();
                browser.refresh();
                state = AppState::kBrowser;
                continue;
            }

            pause_menu.render(runner, cfg);
            vTaskDelay(pdMS_TO_TICKS(16));
        }
    }
}
