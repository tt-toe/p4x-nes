// NesRunner on top of the puNES core.
#include "nes_runner.hpp"

#include "hw/board_p4x.hpp"
#include "nes_dip.hpp"
#include "nes_files.hpp"
#include "nes_palette.hpp"
#include "nes_paths.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <memory>
#include <punes_core.h>
#include <sdkconfig.h>
#include <sys/stat.h>

extern const char dip_cfg_start[] asm("_binary_dip_cfg_start");
extern const char dip_cfg_end[] asm("_binary_dip_cfg_end");

namespace emu {

namespace {

const char* TAG = "nes_core";

struct HeapFree {
    void operator()(uint8_t* p) const { heap_caps_free(p); }
};
using PsramBuffer = std::unique_ptr<uint8_t, HeapFree>;

punes_input_t s_input;
int s_write_buf = 0;

NesDip s_dip;
uint32_t s_dip_started = 0; // value at the last load or reset
uint32_t s_dip_stored = 0;  // value that the next start would use
std::string s_dip_setting;  // returned by dipSettingName()
std::string s_dip_choice;   // returned by dipChoiceName()

bool s_battery_protected = false; // the existing file could not be read: do not overwrite it
size_t s_battery_size = 0;
uint32_t s_battery_crc = 0;

PsramBuffer psramBuffer(size_t size) {
    return PsramBuffer(static_cast<uint8_t*>(heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
}

void* hostAlloc(size_t size, int kind) {
    void* ptr = nullptr;
    if (kind == PUNES_MEM_FAST) {
        ptr = heap_caps_aligned_alloc(64, size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (!ptr) {
            ESP_LOGW(TAG, "No internal RAM for %u bytes, using PSRAM", static_cast<unsigned>(size));
        }
    }
    return ptr ? ptr : heap_caps_aligned_alloc(64, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

std::string dipPath(uint32_t prg_crc32) {
    char path[64];
    std::snprintf(path, sizeof(path), "%s/dip/%08lX.ini", hw::kAppDataDir,
                  static_cast<unsigned long>(prg_crc32));
    return path;
}

bool dipLookup(uint32_t prg_crc32, uint32_t* value) {
    if (!s_dip.load(dip_cfg_start, static_cast<size_t>(dip_cfg_end - dip_cfg_start), prg_crc32)) {
        return false;
    }
    uint32_t stored = s_dip.defaultValue();
    const std::string path = dipPath(prg_crc32);
    recoverFile(path);
    if (FILE* fp = std::fopen(path.c_str(), "r")) {
        char text[64] = {};
        std::fread(text, 1, sizeof(text) - 1, fp);
        std::fclose(fp);
        if (!NesDip::parseIni(text, stored)) {
            ESP_LOGW(TAG, "Ignoring broken %s", path.c_str());
        }
    }
    *value = s_dip.sanitize(stored);
    return true;
}

// The battery data as it would be written to the .sav file.
bool batteryImage(char** data, size_t* size) {
    *data = nullptr;
    *size = 0;
    FILE* fp = open_memstream(data, size);
    if (!fp) {
        return false;
    }
    const bool ok = punes_battery_save(fp);
    return (std::fclose(fp) == 0) && ok && *data;
}

// nes_apu, woken by ringWait() on Core 0
TaskHandle_t s_apu_task = nullptr;

// Core 0, in the middle of a frame: the ring to nes_apu is full.
void ringWait() {
    xTaskNotifyGive(s_apu_task);
    esp_rom_delay_us(20);
}

} // namespace

void NesRunner::coreInit() {
    s_apu_task = static_cast<TaskHandle_t>(apu_task_);
    scaler_.setPaletteRgb888(kNesPaletteRgb888[0], 64);
}

bool NesRunner::coreLoad(std::string* err_out) {
    coreAudioDrain();
    punes_host_t host = {};
    host.alloc = hostAlloc;
    host.release = heap_caps_free;
    host.dip_lookup = dipLookup;
    host.ring_wait = ringWait;

    const std::string sav = buildAuxPath(rom_path_, ".sav");
    recoverFile(sav);
    struct stat st {};
    host.battery = std::fopen(sav.c_str(), "rb");
    s_battery_protected = !host.battery && stat(sav.c_str(), &st) == 0;
    if (s_battery_protected) {
        ESP_LOGE(TAG, "Cannot read %s, it will not be overwritten", sav.c_str());
    }

    s_dip.clear();
    const char* error = nullptr;
    const bool ok = punes_load(rom_buf_, rom_size_, &host, &error);
    if (host.battery) {
        std::fclose(host.battery);
    }
    if (!ok) {
        ESP_LOGE(TAG, "%s: %s", rom_path_.c_str(), error);
        if (err_out) *err_out = error;
        return false;
    }
    // The core keeps its own copy.
    heap_caps_free(rom_buf_);
    rom_buf_ = nullptr;

    s_dip_started = s_dip_stored = punes_dip_get();
    s_battery_size = 0;
    if (punes_has_battery()) {
        char* data = nullptr;
        if (batteryImage(&data, &s_battery_size)) {
            s_battery_crc = crc32(data, s_battery_size);
        }
        std::free(data);
    }
    for (int slot = 0; slot < kStateSlots; ++slot) {
        if (removeForeignState(statePath(slot))) {
            ESP_LOGI(TAG, "Deleted the old state in slot %d", slot + 1);
        }
    }

    punes_input_defaults(&s_input);
    ESP_LOGI(TAG, "Mapper %d, CRC32 %08lX, PRG CRC32 %08lX, %d DIP settings", punes_mapper(),
             static_cast<unsigned long>(punes_rom_crc32()), static_cast<unsigned long>(punes_prg_crc32()),
             s_dip.menuCount());
    return true;
}

void NesRunner::coreUnload() {
    coreAudioDrain();
    if (loaded_ && punes_has_battery() && !s_battery_protected) {
        char* data = nullptr;
        size_t size = 0;
        if (!batteryImage(&data, &size)) {
            ESP_LOGE(TAG, "Out of memory for the battery save");
        } else if (size != s_battery_size || crc32(data, size) != s_battery_crc) {
            const std::string sav = buildAuxPath(rom_path_, ".sav");
            hw::BoardP4X::ensureAppDirs();
            const bool ok = replaceFile(sav, [&](FILE* fp) { return std::fwrite(data, 1, size, fp) == size; });
            ESP_LOGI(TAG, "Battery save %s: %s", ok ? "written" : "FAILED", sav.c_str());
        }
        std::free(data);
    }
    punes_unload();
    s_dip.clear();
}

size_t NesRunner::coreRunFrame(uint8_t pad_mask, int64_t& emu_us, int64_t& apu_us) {
    s_input.pad[0] = pad_mask;
    uint8_t* frame = frame_buf_[s_write_buf];
    const int64_t t0 = esp_timer_get_time();
    punes_run_frame(&s_input, frame);
    const int64_t t1 = esp_timer_get_time();
    emu_us = t1 - t0;

    last_frame_ = frame;
    if (xSemaphoreTake(static_cast<SemaphoreHandle_t>(frame_done_sem_), 0) == pdTRUE) {
        pending_src_ = frame;
        s_write_buf ^= 1;
        xSemaphoreGive(static_cast<SemaphoreHandle_t>(frame_ready_sem_));
    } else {
        // Core 1 still reads the other buffer: do not display this frame and reuse its buffer.
        ++prof_skipped_;
    }

    const int64_t t2 = esp_timer_get_time();
    const size_t samples = punes_audio_render(audio_frame_, hw::AudioOut::kMaxSamplesPerFrame);
    audio_frame_no_ = punes_audio_frame();
    apu_us = esp_timer_get_time() - t2;
    return samples;
}

void NesRunner::coreSetAudioRate(int ppm) {
    punes_audio_set_rate_ppm(ppm);
}

void NesRunner::coreAudioWork() {
    punes_audio_work();
}

void NesRunner::coreAudioMix(int16_t* pcm, size_t count, uint32_t frame) {
    punes_audio_mix(pcm, count, frame);
}

void NesRunner::coreAudioDrain() {
    while (!punes_audio_idle()) {
        xTaskNotifyGive(s_apu_task);
        vTaskDelay(1);
    }
}

uint32_t NesRunner::coreRingWaits() const {
    return punes_audio_ring_waits();
}

void NesRunner::coreReset() {
    coreAudioDrain();
    // Many games read the DIP switches only at power-on.
    punes_reset(punes_dip_get() != s_dip_started);
    s_dip_started = punes_dip_get();
}

bool NesRunner::coreSaveState(int slot) {
    coreAudioDrain();
    const size_t size = punes_state_size();
    const PsramBuffer buf = psramBuffer(size);
    return buf && punes_state_save(buf.get(), size) &&
           writeStateFile(statePath(slot), punes_rom_crc32(), buf.get(), size);
}

bool NesRunner::coreLoadState(int slot) {
    coreAudioDrain();
    const size_t size = punes_state_size();
    const PsramBuffer buf = psramBuffer(size);
    return buf && readStateFile(statePath(slot), punes_rom_crc32(), buf.get(), size) &&
           punes_state_load(buf.get(), size);
}

int NesRunner::dipSettingCount() const {
    return s_dip.menuCount();
}

const char* NesRunner::dipSettingName(int index) const {
    const NesDip::Setting* setting = s_dip.menuSetting(index);
    s_dip_setting = setting ? NesDip::displayText(setting->name, setting->mask, 60) : "";
    return s_dip_setting.c_str();
}

const char* NesRunner::dipChoiceName(int index) const {
    const NesDip::Setting* setting = s_dip.menuSetting(index);
    if (!setting) {
        return "";
    }
    const NesDip::Choice* choice = s_dip.currentChoice(index, punes_dip_get());
    s_dip_choice = NesDip::displayText(choice ? choice->name : "", punes_dip_get() & setting->mask, 31);
    return s_dip_choice.c_str();
}

void NesRunner::stepDip(int index, int dir) {
    punes_dip_set(s_dip.step(index, dir, punes_dip_get()));
}

bool NesRunner::saveDip() {
    const uint32_t value = punes_dip_get();
    if (value == s_dip_stored) {
        return true;
    }
    if (!hw::BoardP4X::isSdMounted()) {
        return false;
    }
    hw::BoardP4X::ensureAppDirs();
    mkdir((std::string(hw::kAppDataDir) + "/dip").c_str(), 0775);
    const std::string text = NesDip::formatIni(value);
    const bool ok = replaceFile(dipPath(punes_prg_crc32()), [&](FILE* fp) { return std::fputs(text.c_str(), fp) >= 0; });
    if (ok) {
        s_dip_stored = value;
    }
    return ok;
}

} // namespace emu
