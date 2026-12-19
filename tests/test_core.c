// Host runner of the puNES core. Prints one line per frame:
//   frame, CRC32 of the 256x240 color indices, total CPU cycles, CRC32 of all PCM so far
//
// usage: test_core <rom.nes> <frames> [--state] [--ppm <file>] [--split | --thread] [--pcm <file>]
//   --state: every 64 frames save the state, run 8 frames, load it again and repeat them
//   --split: VRC7 sound through the ring (punes_audio_work/mix), in this thread
//   --thread: the same, with a second thread that replays the ring and mixes, as nes_apu does;
//             the PCM CRC of each line is then not up to date (except with --state): use --pcm
//   --pcm: writes all samples, 16-bit little-endian
#include "crc.h"
#include "punes_core.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

static void* hostAlloc(size_t size, int kind) {
    (void)kind;
    return malloc(size);
}

static uint8_t scriptedPad(int frame) {
    // Start at first, then a fixed mix of directions and buttons.
    if (frame < 600) return frame % 60 < 4 ? 0x80 : 0;
    uint8_t pad = 0;
    if (frame % 240 < 150) pad |= 0x08;       // Right
    else if (frame % 240 < 200) pad |= 0x04;  // Left
    if (frame % 90 < 20) pad |= 0x10;         // A
    if (frame % 37 < 5) pad |= 0x20;          // B
    if (frame % 113 < 9) pad |= 0x01;         // Up
    if (frame % 131 < 9) pad |= 0x02;         // Down
    if (frame % 600 < 3) pad |= 0x80;         // Start
    return pad;
}

typedef struct {
    uint32_t fb, cycles, pcm;
} Result;

static uint8_t fb[PUNES_WIDTH * PUNES_HEIGHT];
static uint32_t pcm_crc;
static size_t pcm_samples;
static int pcm_peak;
static FILE* pcm_file;
static bool split, threaded, sync_frames;
static size_t split_short; // frames whose VRC7 samples did not cover the frame

// --thread: frames go to the mixing thread through this queue
enum { kQueue = 4 };
static struct {
    int16_t pcm[1024];
    size_t count;
    uint32_t frame;
} queue[kQueue];
static atomic_uint queue_head, queue_tail;
static atomic_bool stop;

static void addPcm(const int16_t* pcm, size_t n) {
    pcm_crc = emu_crc32_continue(pcm, n * 2, pcm_crc);
    pcm_samples += n;
    for (size_t i = 0; i < n; ++i) if (abs(pcm[i]) > pcm_peak) pcm_peak = abs(pcm[i]);
    if (pcm_file) fwrite(pcm, 2, n, pcm_file);
}
static void* mixThread(void* arg) {
    (void)arg;
    while (!atomic_load(&stop) || atomic_load(&queue_tail) != atomic_load(&queue_head)) {
        const unsigned tail = atomic_load(&queue_tail);
        if (tail == atomic_load(&queue_head)) {
            punes_audio_work();
            continue;
        }
        if (punes_audio_mix(queue[tail % kQueue].pcm, queue[tail % kQueue].count, queue[tail % kQueue].frame) !=
            queue[tail % kQueue].count) ++split_short;
        addPcm(queue[tail % kQueue].pcm, queue[tail % kQueue].count);
        atomic_store(&queue_tail, tail + 1);
    }
    return NULL;
}
// waits until the mixing thread took every frame and the ring is empty
static void drain(void) {
    if (!threaded) return;
    while (atomic_load(&queue_tail) != atomic_load(&queue_head) || !punes_audio_idle()) {}
}
static void ringWait(void) {
    if (!threaded) punes_audio_work();
}

static Result runFrame(int frame) {
    punes_input_t in;
    punes_input_defaults(&in);
    in.pad[0] = scriptedPad(frame);
    punes_run_frame(&in, fb);
    int16_t pcm[1024];
    const size_t n = punes_audio_render(pcm, 1024);
    if (threaded) {
        const unsigned head = atomic_load(&queue_head);
        while (head - atomic_load(&queue_tail) >= kQueue) {}
        memcpy(queue[head % kQueue].pcm, pcm, n * 2);
        queue[head % kQueue].count = n;
        queue[head % kQueue].frame = punes_audio_frame();
        atomic_store(&queue_head, head + 1);
        if (sync_frames) drain(); // the PCM CRC of this frame is needed now
    } else {
        if (split && punes_audio_mix(pcm, n, punes_audio_frame()) != n) ++split_short;
        addPcm(pcm, n);
    }
    return (Result){emu_crc32(fb, sizeof(fb)), punes_cycles(), pcm_crc};
}

int main(int argc, char** argv) {
    if (argc < 3) return 2;
    bool state = false;
    const char* ppm = NULL;
    for (int i = 3; i < argc; ++i) {
        if (!strcmp(argv[i], "--state")) state = true;
        else if (!strcmp(argv[i], "--ppm") && i + 1 < argc) ppm = argv[++i];
        else if (!strcmp(argv[i], "--split")) split = true;
        else if (!strcmp(argv[i], "--thread")) split = threaded = true;
        else if (!strcmp(argv[i], "--pcm") && i + 1 < argc) pcm_file = fopen(argv[++i], "wb");
    }
    FILE* f = fopen(argv[1], "rb");
    if (!f) return perror(argv[1]), 1;
    fseek(f, 0, SEEK_END);
    const size_t size = (size_t)ftell(f);
    rewind(f);
    uint8_t* rom = malloc(size);
    if (!rom || fread(rom, 1, size, f) != size) return 1;
    fclose(f);

    const punes_host_t host = {.alloc = hostAlloc, .release = free, .ring_wait = split ? ringWait : NULL};
    sync_frames = state;
    pthread_t thread;
    if (threaded) pthread_create(&thread, NULL, mixThread, NULL);
    const char* error = NULL;
    if (!punes_load(rom, size, &host, &error)) {
        fprintf(stderr, "load: %s\n", error);
        return 1;
    }
    free(rom);
    fprintf(stderr, "mapper %d, CRC32 %08X, PRG %08X, state %zu bytes\n", punes_mapper(), punes_rom_crc32(),
            punes_prg_crc32(), punes_state_size());

    const int frames = atoi(argv[2]);
    int failures = 0;
    for (int i = 0; i < frames; ++i) {
        if (state && i % 64 == 63) {
            const size_t bytes = punes_state_size();
            void* buf = malloc(bytes);
            const uint32_t crc = pcm_crc;
            const size_t samples = pcm_samples;
            Result first[8];
            drain();
            if (!punes_state_save(buf, bytes)) ++failures;
            for (int k = 0; k < 8; ++k) first[k] = runFrame(i + k);
            drain();
            if (!punes_state_load(buf, bytes)) ++failures;
            pcm_crc = crc;
            pcm_samples = samples;
            for (int k = 0; k < 8; ++k) {
                const Result r = runFrame(i + k);
                if (r.fb != first[k].fb || r.pcm != first[k].pcm || r.cycles != first[k].cycles) {
                    fprintf(stderr, "state mismatch at frame %d+%d: fb %d pcm %d\n", i, k, r.fb != first[k].fb,
                            r.pcm != first[k].pcm);
                    ++failures;
                    break;
                }
            }
            free(buf);
            i += 7;
            continue;
        }
        const Result r = runFrame(i);
        if (!state) printf("%d %08X %u %08X\n", i, r.fb, r.cycles, r.pcm);
    }
    if (threaded) {
        atomic_store(&stop, true);
        pthread_join(thread, NULL);
    }
    fprintf(stderr, "%zu samples in %d frames, peak %d\n", pcm_samples, frames, pcm_peak);
    if (split) fprintf(stderr, "split: %zu frames short\n", split_short);
    if (pcm_file) fclose(pcm_file);

    if (ppm && (f = fopen(ppm, "wb"))) {
        fprintf(f, "P5\n%d %d\n63\n", PUNES_WIDTH, PUNES_HEIGHT);
        fwrite(fb, 1, sizeof(fb), f);
        fclose(f);
    }
    punes_unload();
    if (state) fprintf(stderr, failures ? "STATE FAILED\n" : "state OK\n");
    return failures ? 1 : 0;
}
