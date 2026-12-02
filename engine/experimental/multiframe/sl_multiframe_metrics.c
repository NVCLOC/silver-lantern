/* sl_multiframe_metrics.c — see sl_multiframe_metrics.h. GPLv2. */
#include "sl_multiframe_metrics.h"

#include <math.h>
#include <string.h>

static double luma(const fx_t *p)
{
    return (0.2126 * (double)p[0] +
            0.7152 * (double)p[1] +
            0.0722 * (double)p[2]) / 65536.0;
}

static int included(const uint8_t *mask, int p)
{
    return mask == NULL || mask[p] != 0;
}

static double clampd(double v, double lo, double hi)
{
    return v < lo ? lo : (v > hi ? hi : v);
}

int sl_mf_metrics_eval(const fx_t *out, const fx_t *truth, int w, int h,
                       const uint8_t *noise_mask, const uint8_t *ghost_mask,
                       sl_mf_metrics_t *m)
{
    int x, y;
    double sq = 0.0, ghost = 0.0;
    int n_noise = 0, n_ghost = 0;

    /* Laplacian correlation accumulators. */
    double sa = 0.0, sb = 0.0, saa = 0.0, sbb = 0.0, sab = 0.0;
    int n_detail = 0;

    if (!out || !truth || !m || w <= 0 || h <= 0) return -1;

    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            int p = y * w + x;
            double lo = luma(out + (size_t)p * 3);
            double lt = luma(truth + (size_t)p * 3);
            double d = lo - lt;

            if (included(noise_mask, p)) {
                sq += d * d;
                n_noise++;
            }

            if (x > 0 && x < w - 1 && y > 0 && y < h - 1 && included(noise_mask, p)) {
                int l = p - 1, r = p + 1, u = p - w, dn = p + w;
                double ao = 4.0 * lo -
                            luma(out + (size_t)l * 3) - luma(out + (size_t)r * 3) -
                            luma(out + (size_t)u * 3) - luma(out + (size_t)dn * 3);
                double at = 4.0 * lt -
                            luma(truth + (size_t)l * 3) - luma(truth + (size_t)r * 3) -
                            luma(truth + (size_t)u * 3) - luma(truth + (size_t)dn * 3);
                sa += ao; sb += at;
                saa += ao * ao; sbb += at * at; sab += ao * at;
                n_detail++;
            }
        }
    }

    if (ghost_mask) {
        for (y = 0; y < h; y++) {
            for (x = 0; x < w; x++) {
                int p = y * w + x;
                if (ghost_mask[p]) {
                    double d = luma(out + (size_t)p * 3) - luma(truth + (size_t)p * 3);
                    ghost += d < 0 ? -d : d;
                    n_ghost++;
                }
            }
        }
    }

    memset(m, 0, sizeof(*m));
    m->noise_pixels = n_noise;
    m->ghost_pixels = n_ghost;

    if (n_noise > 0) {
        m->noise_rmse = sqrt(sq / (double)n_noise);
        m->psnr_db = m->noise_rmse > 1e-12
                     ? 20.0 * log10(1.0 / m->noise_rmse) : 99.0;
    }
    if (n_ghost > 0) m->ghost_mae = ghost / (double)n_ghost;

    if (n_detail > 0) {
        double cov = (double)n_detail * sab - sa * sb;
        double va = (double)n_detail * saa - sa * sa;
        double vb = (double)n_detail * sbb - sb * sb;
        double den = sqrt(va * vb);
        if (den > 1e-18) m->detail_corr = clampd(cov / den, -1.0, 1.0);
        else if (va < 1e-18 && vb < 1e-18) m->detail_corr = 1.0;
        else m->detail_corr = 0.0;
    }
    return 0;
}
