/* Q8.3c: time q8_preview_quantize (payload/q7/lab.c, compiled with the module's -Os ARMv5TE
 * flags) on one 288x170 Develop Lab render under qemu-arm. Built and run by
 * tools/q8_preview_quality.py; prints the best and mean of N calls and an FNV-1a hash of the
 * packed panel bytes. GPLv2. Part of Silver Lantern. */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "lab.h"

static q8_preview P;
static uint8_t packed[Q8_PV_H * Q8_PV_W], yuv[64];

static double now_ms(void) {
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

int main(int argc, char **argv) {
    unsigned w, h, mx;
    FILE *f = argc > 1 ? fopen(argv[1], "rb") : NULL;
    if (!f || fscanf(f, "P6 %u %u %u", &w, &h, &mx) != 3 || w != Q8_PV_W || h != Q8_PV_H) return 2;
    fgetc(f);
    if (fread(P.rgb, 1, sizeof P.rgb, f) != sizeof P.rgb) return 2;
    fclose(f);
    int n = argc > 2 ? atoi(argv[2]) : 20;
    double best = 1e9, sum = 0;
    for (int i = 0; i < n; ++i) {
        double t0 = now_ms();
        q8_preview_quantize(&P, packed, yuv, 0xFF);
        double d = now_ms() - t0;
        sum += d;
        if (d < best) best = d;
    }
    unsigned fnv = 2166136261u;
    for (unsigned i = 0; i < sizeof packed; ++i) fnv = (fnv ^ packed[i]) * 16777619u;
    printf("best_ms=%.3f mean_ms=%.3f fnv=%08x\n", best, sum / n, fnv);
    return 0;
}
