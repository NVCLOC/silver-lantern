/* ft_math.c - freestanding pow for the runtime's one-time table construction.
 *
 * The frozen engine calls pow only while baking tables and a profile gain:
 *   color.c  sRGB decode/encode LUTs  (exponents 2.4 and 1/2.4)
 *   film.c   tone LUT (0.45 and the profile contrast) and 2^(push/pull)
 * Every per-pixel path is integer/LUT.  A double-precision log/exp pair is therefore
 * sufficient; the verification image compares the resulting tables (and every rendered
 * byte) with a host build that uses the platform's libm pow, so the accuracy claim is
 * measured, not asserted.  No errno, no range table, no host library.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include "ft_support.h"

#define FT_LN2 0.693147180559945309417232121458176568

typedef union { double d; uint64_t u; } ft_double_t;

/* x = m * 2^e with m in [0.5, 1).  Normal doubles only (all callers are positive). */
static double ft_frexp(double x, int *e) {
    ft_double_t v;
    int ex;
    uint64_t sign;
    v.d = x;
    sign = v.u & 0x8000000000000000ull;
    ex = (int)((v.u >> 52) & 0x7ffu);
    if (ex == 0 || ex == 0x7ff) {         /* zero/subnormal/NaN/inf: not used */
        *e = 0;
        return x;
    }
    *e = ex - 1022;
    v.u = sign | ((uint64_t)1022 << 52) | (v.u & 0x000fffffffffffffull);
    return v.d;
}

static double ft_ldexp(double x, int e) {
    ft_double_t v;
    if (e > 1023) e = 1023;
    if (e < -1022) e = -1022;
    v.u = (uint64_t)(e + 1023) << 52;
    return x * v.d;
}

/* log(x) = 2*atanh(s) + e*ln2, s = (m-1)/(m+1), |s| <= 1/3. */
static double ft_log(double x) {
    int e;
    double m = ft_frexp(x, &e);
    double s, s2, term, sum;
    if (m < 0.70710678118654752440) { m *= 2.0; e--; }
    s = (m - 1.0) / (m + 1.0);
    s2 = s * s;
    term = s;
    sum = 0.0;
    for (int k = 1; k <= 29; k += 2) {
        sum += term / (double)k;
        term *= s2;
    }
    return 2.0 * sum + (double)e * FT_LN2;
}

static double ft_exp(double x) {
    int k;
    double r, term, sum;
    if (x > 709.0) return 1e308;
    if (x < -708.0) return 0.0;
    k = (int)(x / FT_LN2 + (x >= 0.0 ? 0.5 : -0.5));
    r = x - (double)k * FT_LN2;
    term = 1.0;
    sum = 1.0;
    for (int i = 1; i <= 16; i++) {
        term *= r / (double)i;
        sum += term;
    }
    return ft_ldexp(sum, k);
}

double pow(double x, double y) {
    if (y == 0.0) return 1.0;
    if (x <= 0.0) return 0.0;             /* callers never pass a negative base */
    return ft_exp(y * ft_log(x));
}
