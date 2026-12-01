/* calib.c — see calib.h. GPLv2. Part of Silver Lantern. */
#include "calib.h"
#include <math.h>
#include <string.h>

int sl_calib_fit_ccm(const fx_t *src, const fx_t *dst, int n, sl_ccm_t *out) {
    /* Solve A (3x3) where columns are CCM rows via normal equations. */
    double G[3][3], B[3][3]; int i, r, c, k;
    if (!src || !dst || !out || n < 3) return -1;
    memset(G, 0, sizeof G);
    memset(B, 0, sizeof B);
    for (i = 0; i < n; i++) {
        double s[3] = { src[3*i]/(double)FX_ONE, src[3*i+1]/(double)FX_ONE, src[3*i+2]/(double)FX_ONE };
        double d[3] = { dst[3*i]/(double)FX_ONE, dst[3*i+1]/(double)FX_ONE, dst[3*i+2]/(double)FX_ONE };
        for (r = 0; r < 3; r++)
            for (c = 0; c < 3; c++) {
                G[r][c] += s[r] * s[c];   /* same for all output channels (shared Gram) */
            }
        for (r = 0; r < 3; r++)
            for (k = 0; k < 3; k++)
                B[k][r] += s[r] * d[k];
    }
    /* Solve G * M^T = B  (M is 3x3 CCM, row-major). Invert G (3x3). */
    {
        double a[3][3], inv[3][3], det;
        memcpy(a, G, sizeof a);
        det = a[0][0]*(a[1][1]*a[2][2]-a[1][2]*a[2][1])
            - a[0][1]*(a[1][0]*a[2][2]-a[1][2]*a[2][0])
            + a[0][2]*(a[1][0]*a[2][1]-a[1][1]*a[2][0]);
        if (det == 0.0) return -2;
        inv[0][0] = (a[1][1]*a[2][2]-a[1][2]*a[2][1])/det;
        inv[0][1] = (a[0][2]*a[2][1]-a[0][1]*a[2][2])/det;
        inv[0][2] = (a[0][1]*a[1][2]-a[0][2]*a[1][1])/det;
        inv[1][0] = (a[1][2]*a[2][0]-a[1][0]*a[2][2])/det;
        inv[1][1] = (a[0][0]*a[2][2]-a[0][2]*a[2][0])/det;
        inv[1][2] = (a[0][2]*a[1][0]-a[0][0]*a[1][2])/det;
        inv[2][0] = (a[1][0]*a[2][1]-a[1][1]*a[2][0])/det;
        inv[2][1] = (a[0][1]*a[2][0]-a[0][0]*a[2][1])/det;
        inv[2][2] = (a[0][0]*a[1][1]-a[0][1]*a[1][0])/det;
        for (r = 0; r < 3; r++)   /* output channel */
            for (c = 0; c < 3; c++) { /* input channel */
                double sum = 0;
                for (k = 0; k < 3; k++) sum += B[r][k] * inv[k][c];
                out->m[r*3+c] = (fx_t)(sum * FX_ONE + (sum >= 0 ? 0.5 : -0.5));
            }
    }
    return 0;
}

void sl_calib_noise_stats(const fx_t *samples, int n, fx_t *mean_out, fx_t *stddev_out) {
    double sum = 0, sq = 0; int i;
    if (!samples || n <= 0) { if (mean_out) *mean_out = 0; if (stddev_out) *stddev_out = 0; return; }
    for (i = 0; i < n; i++) sum += samples[i] / (double)FX_ONE;
    {
        double mean = sum / n;
        for (i = 0; i < n; i++) { double d = samples[i]/(double)FX_ONE - mean; sq += d*d; }
        double var = sq / n;
        if (mean_out) *mean_out = (fx_t)(mean * FX_ONE + 0.5);
        if (stddev_out) *stddev_out = (fx_t)(sqrt(var) * FX_ONE + 0.5);
    }
}