/* color.c — see color.h. GPLv2. Part of Silver Lantern. */
#include "color.h"
#include <math.h>

fx_t    sl_srgb_to_lin[256];     /* 8-bit encoded -> Q16 linear */
uint8_t sl_lin_to_srgb[4096];    /* Q16 linear (12-bit index) -> 8-bit encoded */
static int   s_inited = 0;

/* host-side one-time setup may use float; camera uses the resulting tables only. */
static double srgb_decode(double c) {
    return (c <= 0.04045) ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
static double srgb_encode(double c) {
    return (c <= 0.0031308) ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}

void sl_color_init(void) {
    int i;
    if (s_inited) return;
    for (i = 0; i < 256; i++) {
        double lin = srgb_decode(i / 255.0);
        sl_srgb_to_lin[i] = (fx_t)(lin * FX_ONE + 0.5);
    }
    for (i = 0; i < 4096; i++) {
        double lin = i / 4095.0;
        double enc = srgb_encode(lin);
        int v = (int)(enc * 255.0 + 0.5);
        sl_lin_to_srgb[i] = (uint8_t)iclamp(v, 0, 255);
    }
    s_inited = 1;
}

fx_t sl_lin16_to_fx(uint16_t v, uint16_t white) {
    if (white == 0) return 0;
    if (v >= white) return FX_ONE;
    return (fx_t)(((int64_t)v << FX_SHIFT) / white);
}

/* sl_srgb8_to_linear / sl_linear_to_srgb8 / sl_luma / sl_ccm_apply /
 * sl_wb_apply are static inline in color.h so the hot loops fold them. */
