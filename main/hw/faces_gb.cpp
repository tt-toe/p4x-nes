#include "faces_gb.hpp"

#ifndef HOST_UNIT_TEST
#include <M5Unified.h>
#include <driver/gpio.h>
#include <esp_log.h>
#endif

namespace hw {

void FacesGameboyState::reset() {
    connected_ = false;
    error_count_ = 0;
    next_probe_ms_ = 0;
    current_ = 0;
    previous_ = 0;
    just_pressed_ = 0;
    just_released_ = 0;
    repeated_ = 0;
    repeat_mask_ = 0;
    repeat_next_ms_ = 0;
}

void FacesGameboyState::clearEdges() {
    just_pressed_ = 0;
    just_released_ = 0;
    repeated_ = 0;
}

bool FacesGameboyState::shouldPoll(uint32_t now_ms) const {
    if (connected_) {
        return true;
    }
    return static_cast<int32_t>(now_ms - next_probe_ms_) >= 0;
}

void FacesGameboyState::finalizeEdgesAndRepeat(uint32_t now_ms) {
    just_pressed_ = static_cast<uint8_t>(current_ & ~previous_);
    just_released_ = static_cast<uint8_t>(~current_ & previous_);
    repeated_ = 0;

    constexpr uint8_t kDirMask = kBtnUp | kBtnDown | kBtnLeft | kBtnRight;
    uint8_t dir_now = current_ & kDirMask;
    uint8_t dir_just = just_pressed_ & kDirMask;

    if (dir_just != 0) {
        repeat_mask_ = dir_just;
        repeat_next_ms_ = now_ms + kRepeatDelayMs;
        repeated_ = dir_just;
    } else if ((dir_now & repeat_mask_) != 0 && repeat_mask_ != 0) {
        if (static_cast<int32_t>(now_ms - repeat_next_ms_) >= 0) {
            repeated_ = dir_now & repeat_mask_;
            repeat_next_ms_ = now_ms + kRepeatIntervalMs;
        }
    } else {
        repeat_mask_ = 0;
    }
}

void FacesGameboyState::updateHoldState(uint32_t now_ms) {
    previous_ = current_;
    finalizeEdgesAndRepeat(now_ms);
}

void FacesGameboyState::updateFromRaw(bool io_ok, uint8_t raw_active_low, uint32_t now_ms) {
    previous_ = current_;

    if (!io_ok) {
        if (connected_) {
            if (++error_count_ >= kDisconnectErrorThreshold) {
                connected_ = false;
                current_ = 0;
                next_probe_ms_ = now_ms + kReconnectBackoffMs;
            }
        } else {
            current_ = 0;
            next_probe_ms_ = now_ms + kReconnectBackoffMs;
        }
    } else {
        connected_ = true;
        error_count_ = 0;
        current_ = decodeActiveLow(raw_active_low);
    }

    finalizeEdgesAndRepeat(now_ms);
}

#ifndef HOST_UNIT_TEST
namespace {
const char* TAG = "faces_gb";
}

bool FacesGameboy::readI2cByte(uint8_t* out_raw) {
    uint8_t raw = 0xFF;
    auto res = m5gfx::i2c::transactionRead(M5.In_I2C.getPort(), kI2cAddr, &raw, 1, kI2cFreqHz);
    if (res.has_value()) {
        if (out_raw) {
            *out_raw = raw;
        }
        return true;
    }
    ESP_LOGD(TAG, "I2C0 0x%02X read failed: err=%d (int=%d)",
             kI2cAddr, static_cast<int>(res.error()),
             gpio_get_level(static_cast<gpio_num_t>(kIntPin)));
    return false;
}

void FacesGameboy::init(FacesBottomType bottom_type) {
    // Configure CoreP4X GPIO39 (M5-Bus pin 21) as input with pull-up for Faces1/2 INT
    gpio_config_t io = {};
    io.pin_bit_mask = (1ULL << kIntPin);
    io.mode = GPIO_MODE_INPUT;
    io.pull_up_en = GPIO_PULLUP_ENABLE;
    io.pull_down_en = GPIO_PULLDOWN_DISABLE;
    io.intr_type = GPIO_INTR_DISABLE;
    gpio_config(&io);

    setBottomType(bottom_type);
}

void FacesGameboy::setBottomType(FacesBottomType bottom_type) {
    bottom_type_ = bottom_type;
    state_.reset();
    last_i2c_ms_ = 0;
    last_logged_mask_ = 0;

    uint8_t raw = 0xFF;
    bool ok = readI2cByte(&raw);
    if (ok) {
        state_.updateFromRaw(true, raw, 0);
    }
    ESP_LOGI(TAG, "Faces Bottom set to %s (INT=GPIO%d level=%d, I2C 0x%02X %s, raw=0x%02X)",
             facesBottomName(bottom_type_),
             kIntPin,
             gpio_get_level(static_cast<gpio_num_t>(kIntPin)),
             kI2cAddr,
             ok ? "OK" : "NACK",
             raw);
}

void FacesGameboy::poll(uint32_t now_ms) {
    const int int_level = gpio_get_level(static_cast<gpio_num_t>(kIntPin));
    bool do_read = false;

    switch (bottom_type_) {
        case FacesBottomType::kFaces1:
            // Faces1 Bottom (ATmega328P): immediate read when INT (GPIO39) is LOW,
            // plus a gentle 100ms (10Hz) fallback poll so idle gameplay has minimal I2C overhead.
            if (int_level == 0) {
                do_read = true;
            } else if (state_.shouldPoll(now_ms) && (now_ms - last_i2c_ms_ >= 100)) {
                do_read = true;
            } else {
                state_.updateHoldState(now_ms);
                return;
            }
            break;

        case FacesBottomType::kFaces2:
            // Faces2 Bottom: immediate read on INT LOW + gentle 100ms sync poll
            if (int_level == 0) {
                do_read = true;
            } else if (state_.shouldPoll(now_ms) && (now_ms - last_i2c_ms_ >= 100)) {
                do_read = true;
            } else {
                state_.updateHoldState(now_ms);
                return;
            }
            break;

        case FacesBottomType::kFaces3:
        default:
            // Faces3 Bottom: INT-independent 25ms (40Hz) polling
            if (state_.shouldPoll(now_ms) && (now_ms - last_i2c_ms_ >= 25)) {
                do_read = true;
            } else {
                state_.updateHoldState(now_ms);
                return;
            }
            break;
    }

    if (!do_read) {
        state_.updateHoldState(now_ms);
        return;
    }

    last_i2c_ms_ = now_ms;
    uint8_t raw = 0xFF;
    bool ok = readI2cByte(&raw);

    bool was_connected = state_.isConnected();
    state_.updateFromRaw(ok, raw, now_ms);

    if (was_connected != state_.isConnected()) {
        ESP_LOGI(TAG, "Faces Gameboy (%s) %s",
                 facesBottomName(bottom_type_),
                 state_.isConnected() ? "connected" : "disconnected");
    }

    if (ok && state_.pressed() != last_logged_mask_) {
        last_logged_mask_ = state_.pressed();
        ESP_LOGD(TAG, "[%s] int=%d raw=0x%02X -> pad=0x%02X",
                 facesBottomName(bottom_type_), int_level, raw, last_logged_mask_);
    }
}
#endif

} // namespace hw
