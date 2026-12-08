/* Q8 Live View film preview (Q8_OP_LV_FILM, q7.h).
 *
 * A Live View frame is Canon's own rendering of the scene. Q8's base rendering (STD with
 * HILIGHT STD and CONTR 0: the 30D matrix and the tone fitted to Canon's in-camera JPEGs,
 * render.c) is the model of that rendering, so each display colour is taken back to linear
 * light through the inverse of STD, then rendered by the stock's per-pixel develop path:
 * stock tone (q8_job_encode), the stock's look curves (q8_look_lut) and sl_film_pixel, the
 * path lab.c render_pixels() uses for the Develop Lab. engine/src/lv_film.c reduces that
 * render to a table once; every frame then costs only table lookups.
 *
 * With STD selected the table is close to identity. Grain, halation and bloom are spatial
 * and a CUBE look needs its file, so none of them is part of a Live View frame (CUBE shows
 * as STD). No Canon call, card access or allocation: the session owns `work`.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "lab.h"
#include "render.h"
#include "film.h"
#include "color.h"
#include "lv_film.h"
#include <string.h>

#define LV_MAGIC 0x464C5653u   /* "SVLF" */

typedef struct {
    uint32_t magic;
    uint8_t key[4];            /* stock, highlights, contrast, YUV range of the table */
    sl_lvf_t table;
    uint8_t scratch[2u * SL_LVF_BATCH * 3u];
} q8_lv_work;
typedef char q8_lv_work_fits[sizeof(q8_lv_work) <= Q8_LV_WORK ? 1 : -1];

static sl_profile_t g_prof;
static sl_film_t g_film;
static fx_t g_inv[256];        /* STD display code -> linear (Q16) */

/* Inverse of STD's job encode, per channel: each 8-bit code maps to the middle of the
 * 12-bit linear interval STD encodes to it; a code STD never produces takes the edge of
 * the gap, and code 0 is linear 0. The encode table is monotone, so one ascending scan
 * finds every interval. */
static int invert_std(void) {
    static const uint8_t std[9] = {0, 0, 1, 2, 0, 0, 0, 0, 0};
    uint16_t first[257];
    if (q8_build_film(&g_prof, &g_film, std) != 0) return -1;
    q8_encode_mode(Q8_ENC_JOB);
    unsigned c = 0;
    for (unsigned i = 0; i < 4096u; ++i) {
        unsigned e = q8_job_encode((fx_t)((i * 65536u + 4094u) / 4095u));
        while (c <= e) first[c++] = (uint16_t)i;
    }
    while (c <= 256u) first[c++] = 4096u;
    for (c = 0; c < 256u; ++c) {
        unsigned lo = first[c], hi = first[c + 1];
        unsigned mid = lo < hi ? (lo + hi - 1u) / 2u : (lo < 4096u ? lo : 4095u);
        g_inv[c] = (fx_t)((mid * 65536u + 2047u) / 4095u);
    }
    g_inv[0] = 0;   /* display black says nothing about how deep it was: keep it black */
    return 0;
}

static void lv_render(void *ctx, const uint8_t *in, uint8_t *out, unsigned n) {
    (void)ctx;
    for (unsigned i = 0; i < n; ++i, in += 3, out += 3) {
        fx_t r = sl_srgb8_to_linear(q8_look_lut[0][q8_job_encode(g_inv[in[0]])]);
        fx_t g = sl_srgb8_to_linear(q8_look_lut[1][q8_job_encode(g_inv[in[1]])]);
        fx_t b = sl_srgb8_to_linear(q8_look_lut[2][q8_job_encode(g_inv[in[2]])]);
        sl_film_pixel(&g_film, &r, &g, &b);
        out[0] = sl_linear_to_srgb8(r);
        out[1] = sl_linear_to_srgb8(g);
        out[2] = sl_linear_to_srgb8(b);
    }
}

static int refit(q8_lv_work *w, const uint8_t key[4]) {
    uint8_t o[9] = {key[0], 0, key[1], key[2], 0, 0, 0, 0, 0};
    w->magic = 0;
    if (invert_std() != 0 || q8_build_film(&g_prof, &g_film, o) != 0) return -1;
    q8_encode_mode(Q8_ENC_JOB);
    if (sl_lvf_fit(&w->table, lv_render, NULL, key[3], w->scratch) != 0) return -1;
    memcpy(w->key, key, sizeof w->key);
    w->magic = LV_MAGIC;
    return 0;
}

int q8_lv_film(q8_lv_arg *a) {
    if (!a->ui || !a->frame || !a->work || ((uintptr_t)a->work & 7u) || a->layout > 1u ||
        a->range > 1u)
        return Q7_E_ABI;
    if (!a->ui->lv_film) return 0;
    const volatile uint8_t *o = a->ui->opts;
    uint8_t key[4] = {o[0] == Q8_STOCK_CUBE ? 0u : o[0], o[2], o[3], (uint8_t)a->range};
    if (key[0] >= Q7_STOCKS || key[1] > 2u || key[2] > 4u) return Q7_E_ABI;
    q8_lv_work *w = a->work;
    int rc = 1;
    if (w->magic != LV_MAGIC || memcmp(w->key, key, sizeof key) != 0) {
        if (refit(w, key) != 0) return Q7_E_ABI;
        rc = 2;
    }
    sl_lvf_apply(&w->table, a->frame, a->pairs, (int)a->layout);
    return rc;
}
