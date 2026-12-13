#pragma once

#include <cstdint>

namespace hw {

// Normalized active-high button bitmask shared across Faces Gameboy and VirtualPad.
enum NesButton : uint8_t {
    kBtnUp     = (1u << 0),
    kBtnDown   = (1u << 1),
    kBtnLeft   = (1u << 2),
    kBtnRight  = (1u << 3),
    kBtnA      = (1u << 4),
    kBtnB      = (1u << 5),
    kBtnSelect = (1u << 6),
    kBtnStart  = (1u << 7),
};

// Selectable Faces Bottom generation from the main menu.
//  - Faces1 Bottom: INT-driven (M5-Bus pin 21 = CoreP4X GPIO39, active-low) -> 1-byte I2C0 0x08 read only when INT==0
//  - Faces2 Bottom: INT-driven (GPIO39) + gentle 100ms sync poll
//  - Faces3 Bottom: INT-independent 25ms (40Hz) I2C0 0x08 polling
enum class FacesBottomType : uint8_t {
    kFaces1 = 0,
    kFaces2 = 1,
    kFaces3 = 2,
};

inline const char* facesBottomName(FacesBottomType t) {
    switch (t) {
        case FacesBottomType::kFaces1: return "FACES1";
        case FacesBottomType::kFaces2: return "FACES2";
        case FacesBottomType::kFaces3: return "FACES3";
        default: return "FACES1";
    }
}

// Pure state machine for Faces Gameboy (host-testable without ESP-IDF dependencies).
class FacesGameboyState {
public:
    static constexpr uint32_t kRepeatDelayMs = 350;
    static constexpr uint32_t kRepeatIntervalMs = 90;
    static constexpr uint32_t kReconnectBackoffMs = 500;
    static constexpr uint8_t kDisconnectErrorThreshold = 6;

    void reset();
    void clearEdges();

    // Update from raw active-low I2C byte (0 = pressed, 1 = released).
    void updateFromRaw(bool io_ok, uint8_t raw_active_low, uint32_t now_ms);

    // Keep current button state when INT is high (no new I2C packet), updating edges & auto-repeat.
    void updateHoldState(uint32_t now_ms);

    bool shouldPoll(uint32_t now_ms) const;

    bool isConnected() const { return connected_; }
    uint8_t pressed() const { return current_; }
    uint8_t justPressed() const { return just_pressed_; }
    uint8_t justReleased() const { return just_released_; }
    uint8_t repeated() const { return repeated_; }

    static uint8_t decodeActiveLow(uint8_t raw_active_low) {
        return static_cast<uint8_t>(~raw_active_low);
    }

private:
    void finalizeEdgesAndRepeat(uint32_t now_ms);

    bool connected_ = false;
    uint8_t error_count_ = 0;
    uint32_t next_probe_ms_ = 0;

    uint8_t current_ = 0;
    uint8_t previous_ = 0;
    uint8_t just_pressed_ = 0;
    uint8_t just_released_ = 0;
    uint8_t repeated_ = 0;

    uint8_t repeat_mask_ = 0;
    uint32_t repeat_next_ms_ = 0;
};

// Combined input snapshot (OR of Faces Gameboy + USB-A Gamepad) for UI menus
struct PadInput {
    uint8_t pressed = 0;
    uint8_t just_pressed = 0;
    uint8_t repeated = 0;
};

// Hardware driver for Faces1 / Faces2 / Faces3 Bottom + Faces Gameboy (I2C0 0x08).
class FacesGameboy {
public:
    static constexpr uint8_t kI2cAddr = 0x08;
    static constexpr uint32_t kI2cFreqHz = 100000;
    static constexpr int kIntPin = 39; // CoreP4X M5-Bus pin 21 (Core1 GPIO5 equivalent)

    void init(FacesBottomType bottom_type = FacesBottomType::kFaces1);
    void setBottomType(FacesBottomType bottom_type);
    FacesBottomType bottomType() const { return bottom_type_; }

    void poll(uint32_t now_ms);

    const FacesGameboyState& state() const { return state_; }
    bool isConnected() const { return state_.isConnected(); }
    uint8_t pressed() const { return state_.pressed(); }
    uint8_t justPressed() const { return state_.justPressed(); }
    uint8_t repeated() const { return state_.repeated(); }

private:
    bool readI2cByte(uint8_t* out_raw);

    FacesBottomType bottom_type_ = FacesBottomType::kFaces1;
    FacesGameboyState state_;
    uint32_t last_i2c_ms_ = 0;
    uint8_t last_logged_mask_ = 0;
};

} // namespace hw
