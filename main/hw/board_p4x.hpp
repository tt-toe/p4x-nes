#pragma once

#include <cstdint>
#include <string>

namespace hw {

constexpr int kScreenWidth = 480;
constexpr int kScreenHeight = 480;

constexpr int kSdSpiCsPin = 50;
constexpr int kSdSpiMosiPin = 7;
constexpr int kSdSpiMisoPin = 8;
constexpr int kSdSpiClkPin = 10;

constexpr const char* kSdMountPoint = "/sdcard";
constexpr const char* kAppDataDir = "/sdcard/.p4x-nes";
constexpr const char* kStateDir = "/sdcard/.p4x-nes/states";
constexpr const char* kSaveDir = "/sdcard/.p4x-nes/saves";

class BoardP4X {
public:
    static bool init();
    static bool mountSdCard();
    static void unmountSdCard();
    static bool isSdMounted();

    static void ensureAppDirs();
    static void setBrightness(uint8_t percent);
    static int getBatteryLevel();
    static bool isExternalPower();

private:
    static bool enableL3bRail();
    static bool sd_mounted_;
};

} // namespace hw
