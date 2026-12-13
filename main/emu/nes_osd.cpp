#include "nes_osd.hpp"

#include "hw/audio_out.hpp"
#include "hw/board_p4x.hpp"
#include "hw/faces_gb.hpp"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <esp_heap_caps.h>
#include <esp_log.h>

extern "C" {
#include <bitmap.h>
#include <event.h>
#include <gui.h>
#include <nesinput.h>
#include <nofrendo.h>
#include <noftypes.h>
#include <osd.h>
#include <vid_drv.h>
}

namespace emu {
namespace {

const char* TAG = "nes_osd";

const uint8_t* s_rom_data = nullptr;
size_t s_rom_size = 0;
std::string s_rom_path;
OsdHooks s_hooks = {};

uint8_t s_pad_mask = 0;
uint8_t s_prev_pad_mask = 0;

// Double-buffered 256x240 8-bit indexed framebuffers (with 8px overdraw margin for Nofrendo)
constexpr int kFbWidth = 256;
constexpr int kFbHeight = 240;
constexpr int kFbOverdraw = 8;
bitmap_t* s_fb[2] = {nullptr, nullptr};
int s_write_fb = 0;

void (*s_sound_playfunc)(void* buffer, int size) = nullptr;

uint32_t fnv1a32(const std::string& s) {
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

std::string extractStem(const std::string& path) {
    size_t slash = path.find_last_of("/\\");
    std::string base = (slash == std::string::npos) ? path : path.substr(slash + 1);
    size_t dot = base.find_last_of('.');
    if (dot != std::string::npos && dot > 0) {
        base = base.substr(0, dot);
    }
    // Truncate long stems to keep filenames clean on FATFS
    if (base.size() > 40) {
        base.resize(40);
    }
    return base;
}

int vidInit(int width, int height) {
    (void)width;
    (void)height;
    for (int i = 0; i < 2; ++i) {
        if (!s_fb[i]) {
            s_fb[i] = bmp_create(kFbWidth, kFbHeight, kFbOverdraw);
        }
    }
    s_write_fb = 0;
    return (s_fb[0] && s_fb[1]) ? 0 : -1;
}

void vidShutdown(void) {
    for (int i = 0; i < 2; ++i) {
        if (s_fb[i]) {
            bmp_destroy(&s_fb[i]);
            s_fb[i] = nullptr;
        }
    }
}

int vidSetMode(int width, int height) {
    (void)width;
    (void)height;
    return 0;
}

void vidSetPalette(rgb_t* palette) {
    if (!palette || !s_hooks.on_palette) {
        return;
    }
    uint8_t rgb888[256 * 3];
    for (int i = 0; i < 256; ++i) {
        rgb888[i * 3 + 0] = static_cast<uint8_t>(palette[i].r);
        rgb888[i * 3 + 1] = static_cast<uint8_t>(palette[i].g);
        rgb888[i * 3 + 2] = static_cast<uint8_t>(palette[i].b);
    }
    s_hooks.on_palette(rgb888, 256, s_hooks.user_ctx);
}

void vidClear(uint8 color) {
    if (s_fb[s_write_fb] && s_fb[s_write_fb]->data) {
        std::memset(s_fb[s_write_fb]->data, color,
                    static_cast<size_t>(s_fb[s_write_fb]->pitch) * s_fb[s_write_fb]->height);
    }
}

bitmap_t* vidLockWrite(void) {
    return s_fb[s_write_fb];
}

void vidFreeWrite(int num_dirties, rect_t* dirty_rects) {
    (void)num_dirties;
    (void)dirty_rects;
}

void vidCustomBlit(bitmap_t* primary, int num_dirties, rect_t* dirty_rects) {
    (void)num_dirties;
    (void)dirty_rects;
    if (!primary || !primary->line[0]) {
        return;
    }
    if (s_hooks.on_frame) {
        s_hooks.on_frame(primary->line[0], primary->pitch, s_hooks.user_ctx);
    }
    // Swap write buffer for the next frame so Core 1 can safely read the just-finished buffer
    s_write_fb ^= 1;
}

viddriver_t s_vid_driver = {
    "CoreP4X MIPI-DSI",
    vidInit,
    vidShutdown,
    vidSetMode,
    vidSetPalette,
    vidClear,
    vidLockWrite,
    vidFreeWrite,
    vidCustomBlit,
    false,
};

void dispatchButton(int ev_id, bool now_pressed, bool prev_pressed) {
    if (now_pressed == prev_pressed) {
        return;
    }
    event_t ev = event_get(ev_id);
    if (ev) {
        ev(now_pressed ? INP_STATE_MAKE : INP_STATE_BREAK);
    }
}

} // namespace

void osdSetRomBuffer(const uint8_t* rom_data, size_t rom_size, const std::string& rom_path) {
    s_rom_data = rom_data;
    s_rom_size = rom_size;
    s_rom_path = rom_path;
}

void osdSetHooks(const OsdHooks& hooks) {
    s_hooks = hooks;
}

void osdSetPadMask(uint8_t pad_mask) {
    s_pad_mask = pad_mask;
    dispatchButton(event_joypad1_up,     (s_pad_mask & hw::kBtnUp) != 0,     (s_prev_pad_mask & hw::kBtnUp) != 0);
    dispatchButton(event_joypad1_down,   (s_pad_mask & hw::kBtnDown) != 0,   (s_prev_pad_mask & hw::kBtnDown) != 0);
    dispatchButton(event_joypad1_left,   (s_pad_mask & hw::kBtnLeft) != 0,   (s_prev_pad_mask & hw::kBtnLeft) != 0);
    dispatchButton(event_joypad1_right,  (s_pad_mask & hw::kBtnRight) != 0,  (s_prev_pad_mask & hw::kBtnRight) != 0);
    dispatchButton(event_joypad1_a,      (s_pad_mask & hw::kBtnA) != 0,      (s_prev_pad_mask & hw::kBtnA) != 0);
    dispatchButton(event_joypad1_b,      (s_pad_mask & hw::kBtnB) != 0,      (s_prev_pad_mask & hw::kBtnB) != 0);
    dispatchButton(event_joypad1_select, (s_pad_mask & hw::kBtnSelect) != 0, (s_prev_pad_mask & hw::kBtnSelect) != 0);
    dispatchButton(event_joypad1_start,  (s_pad_mask & hw::kBtnStart) != 0,  (s_prev_pad_mask & hw::kBtnStart) != 0);
    s_prev_pad_mask = s_pad_mask;
}

std::string osdBuildAuxPath(const std::string& rom_path, const char* ext) {
    const bool is_sav = (ext && std::strcmp(ext, ".sav") == 0);
    const char* base_dir = is_sav ? hw::kSaveDir : hw::kStateDir;
    std::string stem = extractStem(rom_path);
    uint32_t hash = fnv1a32(rom_path);

    char out[PATH_MAX + 1];
    std::snprintf(out, sizeof(out), "%s/%s_%08lx%s",
                  base_dir, stem.c_str(), static_cast<unsigned long>(hash), ext ? ext : "");
    return std::string(out);
}

} // namespace emu

// --- C linkage OSD symbols required by Nofrendo ---

extern "C" {

char* osd_getromdata(void) {
    return reinterpret_cast<char*>(const_cast<uint8_t*>(emu::s_rom_data));
}

void osd_getvideoinfo(vidinfo_t* info) {
    info->default_width = emu::kFbWidth;
    info->default_height = emu::kFbHeight;
    info->driver = &emu::s_vid_driver;
}

void osd_getsoundinfo(sndinfo_t* info) {
    info->sample_rate = hw::AudioOut::kSampleRate;
    info->bps = 16;
}

void osd_setsound(void (*playfunc)(void* buffer, int size)) {
    emu::s_sound_playfunc = playfunc;
}

int osd_init(void) {
    emu::s_pad_mask = 0;
    emu::s_prev_pad_mask = 0;
    return 0;
}

void osd_shutdown(void) {
    emu::s_sound_playfunc = nullptr;
}

int osd_installtimer(int frequency, void* func, int funcsize, void* counter, int countersize) {
    (void)frequency;
    (void)func;
    (void)funcsize;
    (void)counter;
    (void)countersize;
    return 0;
}

void osd_fullname(char* fullname, const char* shortname) {
    std::strncpy(fullname, shortname, PATH_MAX);
    fullname[PATH_MAX] = '\0';
}

char* osd_newextension(char* string, char* ext) {
    if (!string || !ext) {
        return string;
    }
    std::string mapped = emu::osdBuildAuxPath(std::string(string), ext);
    std::strncpy(string, mapped.c_str(), PATH_MAX);
    string[PATH_MAX] = '\0';
    return string;
}

void osd_getinput(void) {
    // Input is pushed explicitly before each frame via emu::osdSetPadMask().
}

void osd_getmouse(int* x, int* y, int* button) {
    if (x) *x = 0;
    if (y) *y = 0;
    if (button) *button = 0;
}

int osd_makesnapname(char* filename, int len) {
    (void)filename;
    (void)len;
    return -1;
}

int osd_main(int argc, char* argv[]) {
    (void)argc;
    (void)argv;
    return 0;
}

// Nofrendo log output hook
int osd_loginit(void) { return 0; }
void osd_logshutdown(void) {}
void osd_logprint(const char* string) {
    if (string && string[0] != '\0') {
        ESP_LOGD(emu::TAG, "%s", string);
    }
}

} // extern "C"
