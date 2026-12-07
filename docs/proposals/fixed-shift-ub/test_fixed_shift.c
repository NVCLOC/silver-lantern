/* Proposal-only equivalence harness for engine/src/fixed.h. GPLv2.
 *
 * This file is not part of any build target and does not modify the frozen
 * photography baseline. It compares the Q16.16 helpers against UB-free
 * references over a deterministic set of inputs and prints one digest of all
 * results, so a baseline build and a patched build can be compared byte for
 * byte.
 *
 * The reference arithmetic is written to match the values GCC produces today:
 * signed division truncates toward zero; a negative right shift is emulated as
 * floor division so the expected value does not depend on the host compiler's
 * shift implementation.
 */
#include "fixed.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

static uint32_t digest = 2166136261u;
static unsigned long cases;

static void mix(fx_t v) {
    digest ^= (uint32_t)v;       /* signed -> unsigned is defined modulo 2^32 */
    digest *= 16777619u;
    cases++;
}

static int32_t arshift16(int64_t v) {
    if (v >= 0) return (int32_t)(v >> 16);
    return (int32_t)(-(((-v) + 65535) / 65536));
}

static void check(int ok, const char *what, long long in, long long got, long long want) {
    if (ok) return;
    fprintf(stderr, "FAIL %s(%lld): got %lld, want %lld\n", what, in, got, want);
    exit(1);
}

int main(void) {
    static const int32_t divisors[] = { 1, -1, 2, -2, 3, -3, 7, -7, 10, -10,
                                        97, -97, 1000, -1000, 46341, -46341,
                                        65536, -65536, 1048576, -1048576 };
    static const int32_t edge_numerators[] = { INT32_MIN, INT32_MIN + 1, -1000000,
                                               -1, 0, 1, 1000000, INT32_MAX - 1,
                                               INT32_MAX };
    static const int32_t round_samples[] = { 0, 1, -1, 32767, -32768, 65535,
                                             -65536, 100000, -100000 };
    int32_t v;
    size_t i, e;

    /* fx_from_int: every value with an exactly representable Q16.16 result. */
    for (v = -32768; v <= 32767; v++) {
        int64_t want = (int64_t)v * FX_ONE;
        fx_t got = fx_from_int(v);
        check((int64_t)got == want, "fx_from_int", v, got, (long long)want);
        mix(got);
    }

    /* fx_from_num_den: negative numerators and denominators included. Results
     * outside the Q16.16 range are implementation-defined on conversion, so
     * only exactly representable quotients are compared. */
    for (v = -70000; v <= 70000; v++) {
        for (i = 0; i < sizeof divisors / sizeof divisors[0]; i++) {
            int32_t d = divisors[i];
            int64_t want = ((int64_t)v * FX_ONE) / d;
            fx_t got;
            if (want < INT32_MIN || want > INT32_MAX) continue;
            got = fx_from_num_den(v, d);
            check((int64_t)got == want, "fx_from_num_den", v, got, (long long)want);
            mix(got);
        }
    }
    for (e = 0; e < sizeof edge_numerators / sizeof edge_numerators[0]; e++) {
        for (i = 0; i < sizeof divisors / sizeof divisors[0]; i++) {
            int32_t d = divisors[i];
            int64_t want = ((int64_t)edge_numerators[e] * FX_ONE) / d;
            fx_t got;
            if (want < INT32_MIN || want > INT32_MAX) continue;
            got = fx_from_num_den(edge_numerators[e], d);
            check((int64_t)got == want, "fx_from_num_den edge",
                  edge_numerators[e], got, (long long)want);
            mix(got);
        }
    }

    /* fx_div: negative accumulators are reachable from exposure code. */
    for (v = -70000; v <= 70000; v += 7) {
        for (i = 0; i < sizeof divisors / sizeof divisors[0]; i++) {
            int32_t d = divisors[i];
            int64_t want = ((int64_t)v * FX_ONE) / d;
            fx_t got;
            if (want < INT32_MIN || want > INT32_MAX) continue;
            got = fx_div(v, d);
            check((int64_t)got == want, "fx_div", v, got, (long long)want);
            mix(got);
        }
    }
    for (e = 0; e < sizeof edge_numerators / sizeof edge_numerators[0]; e++) {
        for (i = 0; i < sizeof divisors / sizeof divisors[0]; i++) {
            int32_t d = divisors[i];
            int64_t want = ((int64_t)edge_numerators[e] * FX_ONE) / d;
            fx_t got;
            if (want < INT32_MIN || want > INT32_MAX) continue;
            got = fx_div(edge_numerators[e], d);
            check((int64_t)got == want, "fx_div edge",
                  edge_numerators[e], got, (long long)want);
            mix(got);
        }
    }
    mix(fx_div(12345, 0));       /* documented division-by-zero result */

    /* fx_to_int and fx_round: exercised values and their sign edges. */
    for (v = -70000; v <= 70000; v += 3) {
        int32_t got = fx_to_int(v);
        int32_t want = arshift16(v);
        check(got == want, "fx_to_int", v, got, want);
        mix(got);

        got = fx_round(v);
        want = arshift16((int64_t)v + FX_HALF);
        check(got == want, "fx_round", v, got, want);
        mix(got);
    }
    for (i = 0; i < sizeof round_samples / sizeof round_samples[0]; i++) {
        mix(fx_to_int(round_samples[i]));
        mix(fx_round(round_samples[i]));
    }

    /* fx_mul: signed products and the arithmetic right shift. */
    for (v = -25000; v <= 25000; v += 11) {
        int32_t b = (v * 37) % 65536;
        int64_t want = arshift16((int64_t)v * b);
        fx_t got = fx_mul(v, b);
        check((int64_t)got == want, "fx_mul", v, got, (long long)want);
        mix(got);
    }

    printf("fixed-shift proposal: %lu cases, digest %08" PRIx32 "\n", cases, digest);
    return 0;
}
