#include "board_p4x.hpp"

#include <M5Unified.h>
#include <lgfx/v1/platforms/esp32p4/Panel_DSI.hpp>
#include <utility/M5IOE1_Class.hpp>
#include <cstdio>
#include <cstring>
#include <driver/sdspi_host.h>
#include <driver/spi_common.h>
#include <esp_log.h>
#include <esp_vfs_fat.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <sdmmc_cmd.h>
#include <sys/stat.h>

namespace hw {

namespace {
const char* TAG = "board_p4x";

sdmmc_card_t* s_sd_card = nullptr;
bool s_spi_bus_inited = false;

void mkdirIfNeeded(const char* path) {
    struct stat st {};
    if (stat(path, &st) != 0) {
        mkdir(path, 0775);
    }
}
} // namespace

bool BoardP4X::sd_mounted_ = false;

bool BoardP4X::init() {
    auto cfg = M5.config();
    cfg.clear_display = true;
    cfg.output_power = true;
    cfg.internal_imu = false;
    cfg.internal_rtc = false;
    cfg.internal_spk = true;
    cfg.internal_mic = false;
    cfg.fallback_board = m5::board_t::board_M5CoreP4X;

    M5.begin(cfg);
    M5.Display.setColorDepth(16);
    M5.Display.setRotation(0);
    M5.Display.fillScreen(TFT_BLACK);

    // Lower CST3530 touch I2C clock from 400kHz to 100kHz so Faces1/2/3 Bottom
    // (ATmega328P at 0x08) and M5PM1 share the internal I2C bus reliably.
    if (auto* tp = M5.Display.touch()) {
        auto tcfg = tp->config();
        tcfg.freq = 100000;
        tp->config(tcfg);
        ESP_LOGI(TAG, "CST3530 touch I2C freq set to %lu Hz", static_cast<unsigned long>(tcfg.freq));
    }

    ESP_LOGI(TAG, "M5Unified initialized: board=%d, display=%dx%d",
             static_cast<int>(M5.getBoard()),
             M5.Display.width(),
             M5.Display.height());

    if (!enableL3bRail()) {
        ESP_LOGW(TAG, "Failed to confirm M5IOE1 PYG12 (3V3_L3B) rail; continuing");
    } else {
        // Allow power rail stabilization for microSD and Faces Bottom
        vTaskDelay(pdMS_TO_TICKS(50));
    }

    if (mountSdCard()) {
        ensureAppDirs();
    } else {
        ESP_LOGW(TAG, "microSD not mounted at boot");
    }

    m5::M5PM1_Class::pwr_src_t psrc = m5::M5PM1_Class::pwr_src_t::none;
    bool psrc_ok = M5.Power.M5pm1.getPowerSource(&psrc);
    int16_t vbus_mv = M5.Power.getVBUSVoltage();
    ESP_LOGI(TAG, "Power status: pwr_src=0x%02X (ok=%d), vbus=%dmV, ext_pwr=%d",
             static_cast<unsigned>(psrc), psrc_ok ? 1 : 0, static_cast<int>(vbus_mv),
             isExternalPower() ? 1 : 0);

    return true;
}

bool BoardP4X::enableL3bRail() {
    auto& ioe1 = M5.getIOExpander(0);
    // PYG12: 3V3_L3B rail (microSD + M5-Bus pin 12 3V3)
    ioe1.setHighImpedance(m5::M5IOE1_Class::gpio12, false);
    ioe1.setDirection(m5::M5IOE1_Class::gpio12, true);
    bool ok = ioe1.digitalWrite(m5::M5IOE1_Class::gpio12, true);

    // PYG2: USB-A Host 5V VBUS output (for USB gamepads)
    ioe1.setHighImpedance(m5::M5IOE1_Class::gpio2, false);
    ioe1.setDirection(m5::M5IOE1_Class::gpio2, true);
    bool usb_ok = ioe1.digitalWrite(m5::M5IOE1_Class::gpio2, true);

    ESP_LOGI(TAG, "M5IOE1 PYG12 (3V3_L3B)=%s, PYG2 (USB-A 5V)=%s",
             ok ? "OK" : "FAIL", usb_ok ? "OK" : "FAIL");
    return ok;
}

bool BoardP4X::mountSdCard() {
    if (sd_mounted_) {
        return true;
    }

    sdmmc_host_t host = SDSPI_HOST_DEFAULT();
    host.slot = SPI2_HOST;
    host.max_freq_khz = 20000;

    if (!s_spi_bus_inited) {
        spi_bus_config_t bus_cfg = {};
        bus_cfg.mosi_io_num = kSdSpiMosiPin;
        bus_cfg.miso_io_num = kSdSpiMisoPin;
        bus_cfg.sclk_io_num = kSdSpiClkPin;
        bus_cfg.quadwp_io_num = -1;
        bus_cfg.quadhd_io_num = -1;
        bus_cfg.max_transfer_sz = 32768;

        esp_err_t ret = spi_bus_initialize(static_cast<spi_host_device_t>(host.slot), &bus_cfg, SPI_DMA_CH_AUTO);
        if (ret != ESP_OK && ret != ESP_ERR_INVALID_STATE) {
            ESP_LOGE(TAG, "spi_bus_initialize failed: %s", esp_err_to_name(ret));
            return false;
        }
        s_spi_bus_inited = true;
    }

    sdspi_device_config_t slot_config = SDSPI_DEVICE_CONFIG_DEFAULT();
    slot_config.gpio_cs = static_cast<gpio_num_t>(kSdSpiCsPin);
    slot_config.host_id = static_cast<spi_host_device_t>(host.slot);

    esp_vfs_fat_sdmmc_mount_config_t mount_config = {};
    mount_config.format_if_mount_failed = false;
    mount_config.max_files = 8;
    mount_config.allocation_unit_size = 16 * 1024;

    esp_err_t ret = esp_vfs_fat_sdspi_mount(kSdMountPoint, &host, &slot_config, &mount_config, &s_sd_card);
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "First microSD mount failed (%s); power-cycling 3V3_L3B rail...", esp_err_to_name(ret));
        auto& ioe1 = M5.getIOExpander(0);
        ioe1.digitalWrite(m5::M5IOE1_Class::gpio12, false);
        vTaskDelay(pdMS_TO_TICKS(80));
        ioe1.digitalWrite(m5::M5IOE1_Class::gpio12, true);
        vTaskDelay(pdMS_TO_TICKS(100));
        ret = esp_vfs_fat_sdspi_mount(kSdMountPoint, &host, &slot_config, &mount_config, &s_sd_card);
    }
    if (ret != ESP_OK) {
        ESP_LOGW(TAG, "Failed to mount microSD at %s: %s", kSdMountPoint, esp_err_to_name(ret));
        s_sd_card = nullptr;
        sd_mounted_ = false;
        return false;
    }

    sd_mounted_ = true;
    ESP_LOGI(TAG, "microSD mounted: %s (%.1f MB)",
             s_sd_card->cid.name,
             (static_cast<double>(s_sd_card->csd.capacity) * s_sd_card->csd.sector_size) / (1024.0 * 1024.0));
    return true;
}

void BoardP4X::unmountSdCard() {
    if (!sd_mounted_) {
        return;
    }
    esp_vfs_fat_sdcard_unmount(kSdMountPoint, s_sd_card);
    s_sd_card = nullptr;
    sd_mounted_ = false;
}

bool BoardP4X::isSdMounted() {
    return sd_mounted_;
}

void BoardP4X::ensureAppDirs() {
    if (!sd_mounted_) {
        return;
    }
    mkdirIfNeeded(kAppDataDir);
    mkdirIfNeeded(kStateDir);
    mkdirIfNeeded(kSaveDir);
    mkdirIfNeeded(kScreenshotDir);
}

void BoardP4X::setBrightness(uint8_t percent) {
    if (percent < 10) {
        percent = 10;
    }
    if (percent > 100) {
        percent = 100;
    }
    uint8_t raw = static_cast<uint8_t>((percent * 255u) / 100u);
    M5.Display.setBrightness(raw);
}

int BoardP4X::getBatteryLevel() {
    return M5.Power.getBatteryLevel();
}

bool BoardP4X::isExternalPower() {
    m5::M5PM1_Class::pwr_src_t src = m5::M5PM1_Class::pwr_src_t::none;
    if (M5.Power.M5pm1.getPowerSource(&src)) {
        if ((src & (m5::M5PM1_Class::pwr_src_t::vin | m5::M5PM1_Class::pwr_src_t::vinout)) != 0) {
            return true;
        }
    }
    int16_t vbus_mv = M5.Power.getVBUSVoltage();
    return vbus_mv >= 4000;
}

bool BoardP4X::saveScreenshotBmp(const uint16_t* fb_rgb565, int width, int height,
                                 bool rot180,
                                 std::string* out_path) {
    if (!sd_mounted_ || !fb_rgb565 || width <= 0 || height <= 0 || width > 512) {
        return false;
    }
    mkdirIfNeeded(kScreenshotDir);

    static int s_next_idx = 1;
    char path[96];
    struct stat st {};
    while (s_next_idx <= 9999) {
        std::snprintf(path, sizeof(path), "%s/shot_%04d.bmp", kScreenshotDir, s_next_idx);
        if (stat(path, &st) != 0) {
            break;
        }
        ++s_next_idx;
    }
    if (s_next_idx > 9999) {
        return false;
    }

    FILE* fp = std::fopen(path, "wb");
    if (!fp) {
        ESP_LOGE(TAG, "Failed to open screenshot file: %s", path);
        return false;
    }

    const uint32_t row_bytes = static_cast<uint32_t>((width * 3 + 3) & ~3);
    const uint32_t img_bytes = row_bytes * static_cast<uint32_t>(height);
    const uint32_t file_bytes = 54u + img_bytes;

    uint8_t hdr[54] = {};
    hdr[0] = 'B';
    hdr[1] = 'M';
    hdr[2] = static_cast<uint8_t>(file_bytes & 0xFF);
    hdr[3] = static_cast<uint8_t>((file_bytes >> 8) & 0xFF);
    hdr[4] = static_cast<uint8_t>((file_bytes >> 16) & 0xFF);
    hdr[5] = static_cast<uint8_t>((file_bytes >> 24) & 0xFF);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = static_cast<uint8_t>(width & 0xFF);
    hdr[19] = static_cast<uint8_t>((width >> 8) & 0xFF);
    hdr[22] = static_cast<uint8_t>(height & 0xFF);
    hdr[23] = static_cast<uint8_t>((height >> 8) & 0xFF);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = static_cast<uint8_t>(img_bytes & 0xFF);
    hdr[35] = static_cast<uint8_t>((img_bytes >> 8) & 0xFF);
    hdr[36] = static_cast<uint8_t>((img_bytes >> 16) & 0xFF);
    hdr[37] = static_cast<uint8_t>((img_bytes >> 24) & 0xFF);

    bool ok = (std::fwrite(hdr, 1, sizeof(hdr), fp) == sizeof(hdr));
    uint8_t row_buf[512 * 3] = {};
    for (int y = height - 1; y >= 0 && ok; --y) {
        const uint16_t* src_row = rot180
            ? (fb_rgb565 + (height - 1 - y) * width)
            : (fb_rgb565 + y * width);
        for (int x = 0; x < width; ++x) {
            uint16_t c = rot180 ? src_row[width - 1 - x] : src_row[x];
            uint8_t r5 = static_cast<uint8_t>((c >> 11) & 0x1Fu);
            uint8_t g6 = static_cast<uint8_t>((c >> 5) & 0x3Fu);
            uint8_t b5 = static_cast<uint8_t>(c & 0x1Fu);
            row_buf[x * 3 + 0] = static_cast<uint8_t>((b5 << 3) | (b5 >> 2));
            row_buf[x * 3 + 1] = static_cast<uint8_t>((g6 << 2) | (g6 >> 4));
            row_buf[x * 3 + 2] = static_cast<uint8_t>((r5 << 3) | (r5 >> 2));
        }
        if (std::fwrite(row_buf, 1, row_bytes, fp) != row_bytes) {
            ok = false;
        }
    }

    std::fclose(fp);
    if (ok) {
        ++s_next_idx;
        if (out_path) *out_path = path;
        ESP_LOGI(TAG, "Screenshot saved: %s (%lu bytes)", path, static_cast<unsigned long>(file_bytes));
    } else {
        ESP_LOGE(TAG, "Failed writing screenshot: %s", path);
    }
    return ok;
}

bool BoardP4X::captureDisplayBmp(std::string* out_path) {
    if (!sd_mounted_) {
        return false;
    }
    auto* panel = M5.Display.getPanel();
    if (panel && panel->getBus() && panel->getBus()->busType() == lgfx::bus_type_t::bus_dsi) {
        auto* dsi = static_cast<lgfx::Panel_DSI*>(panel);
        auto* buf = static_cast<const uint16_t*>(dsi->config_detail().buffer);
        if (buf && M5.Display.width() == kScreenWidth && M5.Display.height() == kScreenHeight) {
            uint8_t total_rot = (panel->config().offset_rotation + M5.Display.getRotation()) & 3;
            bool rot180 = (total_rot == 2);
            return saveScreenshotBmp(buf, kScreenWidth, kScreenHeight, rot180, out_path);
        }
    }
    return false;
}

} // namespace hw
