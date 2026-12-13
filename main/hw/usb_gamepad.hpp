#pragma once

#include "faces_gb.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace hw {

enum class UsbPadProtocol : uint8_t {
    kUnknown = 0,
    kHidGamepad,
    kHidKeyboard,
    kXInput,
};

// Pure report decoder (host-testable without ESP-IDF USB stack)
class UsbGamepadDecoder {
public:
    static uint8_t decodeHidGamepad(const uint8_t* data, size_t len);
    static uint8_t decodeHidKeyboard(const uint8_t* data, size_t len);
    static uint8_t decodeXInput(const uint8_t* data, size_t len);
    static uint8_t decodeHatSwitch(uint8_t hat);
};

// USB-A Host gamepad driver for M5Stack CoreP4X (ESP32-P4 USB Host).
// Supports generic USB HID gamepads (DirectInput/8BitDo/retro pads), XInput controllers,
// and USB HID boot keyboards with hot-plug support.
class UsbGamepad {
public:
    bool init();
    void update(uint32_t now_ms);

    bool isConnected() const { return connected_.load(std::memory_order_relaxed); }
    uint8_t pressed() const { return state_.pressed(); }
    uint8_t justPressed() const { return state_.justPressed(); }
    uint8_t repeated() const { return state_.repeated(); }

private:
    std::atomic<bool> connected_{false};
    std::atomic<uint8_t> raw_mask_{0};
    FacesGameboyState state_;
};

} // namespace hw
