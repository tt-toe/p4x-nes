// Compares the integer mixer with the original double formulas of puNES (audio/blipbuf.c, core/apu.h).
#include "punes_mixer.h"
#include <stdlib.h>

enum { master_vol = 65536 / 15 };
static int failures, worst;

static void check(const char* name, int integer, double original) {
    // The original stores the sum in an SWORD, so compare modulo 65536.
    const int error = abs((SWORD)(integer - (int)original));
    if (error > worst) worst = error;
    if (error > 1 && ++failures < 20) printf("%s: %d != %f\n", name, integer, original);
}

#define ext_gain(f) (master_vol * ((double)((f) * 1.0)) / 100)

int main(void) {
    // MMC5: two pulses 0-15, PCM 0-255
    for (int s = 0; s <= 30; ++s)
        for (int p = 0; p < 256; ++p)
            check("MMC5", punes_ext_scale(punes_ext_gain(s, 100) + punes_ext_gain(p, 20)),
                  s * ext_gain(10.0f) + p * ext_gain(2.0f));
    // FME7: three squares, SWORD
    for (int s = -200; s <= 200; ++s)
        check("FME7", punes_ext_scale(punes_ext_gain(s, 50)), s * ext_gain(5.0f));
    for (int s = 0; s <= 30; ++s)
        for (int w = 0; w < 256; ++w)
            check("VRC6", punes_ext_scale(punes_ext_gain(s, 50) + punes_ext_gain(w, 7)),
                  s * ext_gain(5.0f) + w * ext_gain(0.7f));
    for (int s = -2048; s <= 2048; ++s) check("gain 1", punes_ext_scale(punes_ext_gain(s, 10)), s * ext_gain(1.0f));
    for (int s = 0; s < 256; ++s) check("518", punes_ext_scale(punes_ext_gain(s, 80)), s * ext_gain(8.0f));
    for (int channels = 1; channels <= 8; ++channels)
        for (int out = -120; out <= 105; ++out)  // (0..15 - 8) * 0..15
            if (punes_n163_channel(out, channels) != (int)((double)out * (2.5f / (double)channels))) ++failures;  // summed and scaled later: must be exact
    for (int s = -23000; s <= 23000; ++s) check("pre amp", punes_pre_amp(s), (float)s * 1.4f);
    if (punes_pre_amp(32767) != 32767 || punes_pre_amp(-32768) != -32768) ++failures;
    printf("mixer: largest error %d LSB, %d failures\n", worst, failures);
    return failures != 0;
}
