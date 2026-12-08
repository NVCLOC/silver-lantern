/* bridge_develop.c - 8-bit (develop) and 16-bit (develop16) RAW development
 * command handlers for the desktop darkroom bridge.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_internal.h"

/* ---------- develop16: high-precision 16-bit TIFF / linear DNG ---------- */

typedef struct {
    sl_hidpi_writer_t *writer;
    bridge_pv_t *pv;
    int height;
    double progress_lo, progress_hi;
    int failed;
} hidpi_emit_ctx_t;

static int hidpi_emit_u16_cb(int y, const uint16_t *rgb16, int width, void *user) {
    hidpi_emit_ctx_t *ec = (hidpi_emit_ctx_t *)user;
    if (!ec || !ec->writer) return -1;
    if (sl_hidpi_row(ec->writer, rgb16) != 0) { ec->failed = 1; return -1; }
    if (ec->pv) bridge_pv_accum16(ec->pv, y, rgb16, width);
    if ((y & 31) == 0 || y + 1 == ec->height)
        bridge_progress(ec->progress_lo + (ec->progress_hi - ec->progress_lo) *
                        ((double)(y + 1) / (double)ec->height), "encode");
    return 0;
}

typedef struct {
    sl_hidpi_dev_t dev;
    int width, height, rows_received;
    uint16_t *rowbuf[3];
    fx_t *linear;                 /* 3*width, Q16 linear scene RGB */
    uint16_t *out_row;            /* 3*width, output encoding */
    int out_srgb;
    sl_fx16_stream_t *fx16s;      /* optional 16-bit streaming advanced film */
    hidpi_emit_ctx_t *emit_ctx;   /* single exposure: direct row output */
    sl_expo_t *expo_rows;         /* multiple exposures: one stage per row */
} hidpi_state_t;

static int hidpi_emit(hidpi_state_t *st, int y,
                      const uint16_t *prev, const uint16_t *curr, const uint16_t *next) {
    if (!st || y < 0 || y >= st->height) return 0;
    sl_hidpi_demosaic_row(prev, curr, next, y, &st->dev, st->linear);
    if (st->expo_rows) {
        sl_expo_add_frame(&st->expo_rows[y], st->linear);
        return 0;
    }
    sl_hidpi_render_row(&st->dev, st->linear, st->width, st->out_row, st->out_srgb);
    if (g_have_lut) sl_lutf_apply_u16(&g_lut, st->out_row, st->width);
    if (st->fx16s) {
        if (sl_fx16_stream_push(st->fx16s, y, st->out_row, st->width) != 0) return -1;
        return 0;
    }
    return hidpi_emit_u16_cb(y, st->out_row, st->width, st->emit_ctx);
}

static int hidpi_row_cb(int row, const uint16_t *row_pixels, int width, void *user) {
    hidpi_state_t *st = (hidpi_state_t *)user;
    int slot = row % 3;
    if (!st || !row_pixels || row < 0 || row >= st->height || width != st->width) return -1;
    memcpy(st->rowbuf[slot], row_pixels, (size_t)st->width * sizeof(uint16_t));
    st->rows_received = row + 1;
    if (row == 0) return 0;
    if (row == 1) {
        if (hidpi_emit(st, 0, st->rowbuf[0], st->rowbuf[0], st->rowbuf[1]) != 0) return -1;
        if (st->height == 2 &&
            hidpi_emit(st, 1, st->rowbuf[0], st->rowbuf[1], st->rowbuf[1]) != 0) return -1;
        return 0;
    }
    if (hidpi_emit(st, row - 1, st->rowbuf[(row - 2) % 3], st->rowbuf[(row - 1) % 3],
                   st->rowbuf[row % 3]) != 0) return -1;
    if (row == st->height - 1)
        if (hidpi_emit(st, row, st->rowbuf[(row - 1) % 3], st->rowbuf[row % 3],
                       st->rowbuf[row % 3]) != 0) return -1;
    return 0;
}

static int hidpi_dev_load(const char *path, sl_hidpi_dev_t *d, int width, int height) {
    sl_cr2_meta_t m;
    if (sl_cr2_parse_metadata(path, &m) != 0) return -1;
    sl_hidpi_dev_init(d, &m);
    d->width = width;
    d->height = height;
    return 0;
}

static int hidpi_decode_one(const char *path, const char *sln, uint32_t entry,
                            const char *work_root, hidpi_state_t *st) {
    char src_tmp[1200];
    int is_tmp = 0;
    if (sln) {
        snprintf(src_tmp, sizeof src_tmp, "%s/dev16-src-%u.cr2", work_root, entry);
        if (bridge_extract_entry(sln, entry, src_tmp) != 0) return -1;
        path = src_tmp;
        is_tmp = 1;
    }
    if (hidpi_dev_load(path, &st->dev, st->width, st->height) != 0) {
        if (is_tmp) remove(src_tmp);
        return -1;
    }
    st->rows_received = 0;
    if (sl_cr2f_stream(path, &g_cal, hidpi_row_cb, st) != 0) {
        if (is_tmp) remove(src_tmp);
        return -1;
    }
    if (is_tmp) remove(src_tmp);
    if (st->rows_received == 1) {
        if (hidpi_emit(st, 0, st->rowbuf[0], st->rowbuf[0], st->rowbuf[0]) != 0)
            return -1;
    }
    return st->rows_received == st->height ? 0 : -1;
}

int bridge_cmd_develop16(int argc, char **argv) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *fmt_name = bridge_opt(argc, argv, "--format");
    const char *fusion = bridge_opt(argc, argv, "--fusion");
    const char *sln = bridge_opt(argc, argv, "--sln");
    const char *work_root = bridge_opt(argc, argv, "--work-root");
    const char *profile = bridge_opt(argc, argv, "--profile");
    const char *preview = bridge_opt(argc, argv, "--preview");
    const char *captured = bridge_opt(argc, argv, "--captured-at");
    const char *source_name = bridge_opt(argc, argv, "--source-name");
    double exposure_seconds = bridge_opt_double(argc, argv, "--exposure-time", 0.0);
    double fnumber = bridge_opt_double(argc, argv, "--fnumber", 0.0);
    double bias_ev = bridge_clampd(bridge_opt_double(argc, argv, "--push", 0.0), -4.0, 4.0);
    int iso = bridge_opt_int(argc, argv, "--iso", 0);
    int seed = bridge_opt_int(argc, argv, "--seed", 1);
    int preview_w = bridge_opt_int(argc, argv, "--preview-max-w", 0);
    int preview_h = bridge_opt_int(argc, argv, "--preview-max-h", 0);
    int start = bridge_positional_start(argc, argv);
    int nraw = argc - start;
    int i;
    sl_hidpi_format format;
    sl_hidpi_meta_t meta;
    sl_hidpi_dev_t first_dev;
    bridge_film_t bfilm;
    char ferr[256];
    int width = 0, height = 0, npix = 0, srgb;
    hidpi_state_t state;
    hidpi_emit_ctx_t emit_ctx;
    bridge_pv_t pv;
    sl_fx16_stream_t *fx16s = NULL;
    size_t film_stream_mem = 0;
    fx_t *acc = NULL;
    sl_expo_t *expo_rows = NULL;
    fx_t *render_fx = NULL;
    uint16_t *render_u16 = NULL;
    sl_hidpi_writer_t *writer = NULL;
    char *tmp = NULL;
    char src_tmp[1200];
    uint32_t sln_entries[SLN_MAX_EXPOSURES];
    const char *fail_msg = NULL;

    memset(&state, 0, sizeof state);
    memset(&emit_ctx, 0, sizeof emit_ctx);
    memset(&pv, 0, sizeof pv);
    memset(&meta, 0, sizeof meta);
    memset(&first_dev, 0, sizeof first_dev);
    memset(&bfilm, 0, sizeof bfilm);

    if (!out || !fmt_name) return bridge_fail("develop16 needs --out and --format");
    if (strcmp(fmt_name, "tiff16") == 0) format = SL_HIDPI_TIFF16;
    else if (strcmp(fmt_name, "dng") == 0) format = SL_HIDPI_DNG;
    else return bridge_fail("format must be tiff16 or dng (experimental high-precision export)");
    if (nraw <= 0) return bridge_fail("develop16 needs at least one CR2 source");

    if (bridge_load_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0)
        return bridge_fail(ferr);

    if (format == SL_HIDPI_DNG) {
        if (g_have_lut)
            return bridge_fail("a LUT grades display sRGB; a DNG stores scene-linear camera data");
        if (bfilm.active)
            return bridge_fail("film processing grades display sRGB; a DNG stores scene-linear camera data");
    } else if (bfilm.active && !bfilm.is_advanced) {
        return bridge_fail("the legacy film renderer is 8-bit; use the advanced film engine for 16-bit TIFF");
    }

    if (bridge_validate_develop_sources(argc, argv, sln, out, preview, start, nraw) != 0)
        return 1;

    if (fusion && strcmp(fusion, "hdr") == 0)
        return bridge_develop_hdr(argc, argv, sln, argv + start, nraw, fmt_name, &bfilm, seed);
    if (fusion && strcmp(fusion, "blend") != 0)
        return bridge_fail("develop16 --fusion must be blend or hdr");
    if (sln && !work_root) return bridge_fail("developing SLN entries in 16-bit needs --work-root");

    if (sln) {
        for (i = 0; i < nraw; i++)
            if (bridge_parse_entry(argv[start + i], &sln_entries[i]) != 0)
                return bridge_fail("SLN sources are entry numbers");
    }

    for (i = 0; i < nraw; i++) {
        sl_cr2_meta_t m;
        sl_cr2_exif_t ex;
        const char *path = argv[start + i];
        int w = 0, h = 0, is_tmp = 0;
        if (sln) {
            snprintf(src_tmp, sizeof src_tmp, "%s/dev16-probe-%u.cr2", work_root, sln_entries[i]);
            if (bridge_extract_entry(sln, sln_entries[i], src_tmp) != 0)
                return bridge_fail("SLN entry failed its checksum or could not be extracted");
            path = src_tmp;
            is_tmp = 1;
        } else if (!sln_is_cr2_file(path)) {
            return bridge_fail("develop16 sources must be CR2 files");
        }
        if (sl_cr2_parse_metadata(path, &m) != 0 || bridge_cr2_dims(path, &w, &h) != 0) {
            if (is_tmp) remove(src_tmp);
            return bridge_fail("cannot read a CR2 source");
        }
        if (i == 0) {
            width = w;
            height = h;
            npix = w * h;
            meta.source_bits = m.bits_per_sample > 0 ? m.bits_per_sample : 12;
            snprintf(meta.model, sizeof meta.model, "%.*s", (int)sizeof m.model - 1, m.model);
            if (strncmp(m.model, "Canon", 5) == 0)
                snprintf(meta.make, sizeof meta.make, "Canon");
            if (hidpi_dev_load(path, &first_dev, width, height) != 0) {
                if (is_tmp) remove(src_tmp);
                return bridge_fail("cannot read the first CR2");
            }
            if (sl_cr2_exif_read(path, &ex) == 0) {
                if (exposure_seconds <= 0.0 && ex.has_shutter) exposure_seconds = ex.exposure_seconds;
                if (fnumber <= 0.0 && ex.has_fnumber) fnumber = ex.fnumber;
                if (iso <= 0 && ex.has_iso) iso = ex.iso;
                if ((!captured || !*captured) && ex.captured_at[0])
                    snprintf(meta.captured_at, sizeof meta.captured_at, "%s", ex.captured_at);
            }
        } else if (w != width || h != height) {
            if (is_tmp) remove(src_tmp);
            return bridge_fail("exposures have different dimensions");
        }
        if (is_tmp) remove(src_tmp);
    }

    if (captured && *captured) snprintf(meta.captured_at, sizeof meta.captured_at, "%s", captured);
    if (source_name) snprintf(meta.source_name, sizeof meta.source_name, "%s", source_name);
    meta.exposure_seconds = exposure_seconds;
    meta.fnumber = fnumber;
    meta.iso = iso;
    meta.exposure_bias_ev = bias_ev;
    meta.frames = nraw;

    srgb = format == SL_HIDPI_TIFF16;
    meta.black_level = first_dev.black;
    meta.white_level = first_dev.white;
    meta.wb_r_q16 = (unsigned)first_dev.wb_r;
    meta.wb_g_q16 = (unsigned)first_dev.wb_g;
    meta.wb_b_q16 = (unsigned)first_dev.wb_b;

    if (bridge_pv_init(&pv, preview, width, height, preview_w, preview_h, srgb) != 0) {
        fail_msg = "out of memory for 16-bit development";
        goto cleanup;
    }

    state.width = width;
    state.height = height;
    state.linear = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)width);
    state.out_row = (uint16_t *)malloc(sizeof(uint16_t) * 3u * (size_t)width);
    for (i = 0; i < 3; i++)
        state.rowbuf[i] = (uint16_t *)malloc(sizeof(uint16_t) * (size_t)width);
    if (!state.linear || !state.out_row || !state.rowbuf[0] || !state.rowbuf[1] || !state.rowbuf[2]) {
        fail_msg = "out of memory for 16-bit development";
        goto cleanup;
    }

    if (nraw > 1) {
        acc = (fx_t *)calloc(3u * (size_t)npix, sizeof(fx_t));
        expo_rows = (sl_expo_t *)calloc((size_t)height, sizeof(sl_expo_t));
        if (!acc || !expo_rows) {
            fail_msg = "out of memory for 16-bit development";
            goto cleanup;
        }
        for (i = 0; i < height; i++) {
            sl_expo_init(&expo_rows[i], acc + (size_t)i * 3u * (size_t)width, width,
                         bridge_parse_blend(bridge_opt(argc, argv, "--blend")));
            if (expo_rows[i].mode == SL_BLEND_WEIGHTED)
                sl_expo_set_weight(&expo_rows[i],
                                   bridge_fx_from_double(bridge_clampd(bridge_opt_double(argc, argv, "--weight", 1.0), 0.0, 1.0)));
            if (expo_rows[i].mode == SL_BLEND_ADD)
                sl_expo_set_gain(&expo_rows[i],
                                 bridge_fx_from_double(bridge_clampd(bridge_opt_double(argc, argv, "--weight", 1.0), 0.0, 1.0)));
        }
        state.expo_rows = expo_rows;
    }

    tmp = bu_part_path(out);
    if (!tmp) { fail_msg = "out of memory for 16-bit development"; goto cleanup; }

    if (nraw == 1) {
        writer = sl_hidpi_begin(tmp, width, height, format, &meta);
        if (!writer) { fail_msg = "cannot open 16-bit output"; goto cleanup; }
        emit_ctx.writer = writer;
        emit_ctx.pv = pv.img ? &pv : NULL;
        emit_ctx.height = height;
        emit_ctx.progress_lo = 0.06;
        emit_ctx.progress_hi = 0.97;
        state.emit_ctx = &emit_ctx;
        state.out_srgb = srgb;
        if (bfilm.active && bfilm.is_advanced && format == SL_HIDPI_TIFF16) {
            fx16s = sl_fx16_stream_new(width, height, &bfilm.fx, (uint32_t)seed,
                                       hidpi_emit_u16_cb, &emit_ctx);
            if (!fx16s) { fail_msg = "out of memory for 16-bit development"; goto cleanup; }
            film_stream_mem = sl_fx16_stream_peak_memory(fx16s);
            state.fx16s = fx16s;
        }
        bridge_progress(0.02, "develop");
        if (hidpi_decode_one(argv[start], sln, sln ? sln_entries[0] : 0u, work_root, &state) != 0) {
            fail_msg = "16-bit RAW development failed";
            goto cleanup;
        }
        if (fx16s) {
            if (sl_fx16_stream_finish(fx16s) != 0 || emit_ctx.failed) {
                fail_msg = "16-bit output encode failed";
                goto cleanup;
            }
            sl_fx16_stream_free(fx16s);
            fx16s = NULL;
            state.fx16s = NULL;
        }
        if (!sl_hidpi_end(writer)) { writer = NULL; fail_msg = "16-bit output encode failed"; goto cleanup; }
        writer = NULL;
    } else {
        for (i = 0; i < nraw; i++) {
            double hi = 0.02 + 0.60 * ((double)(i + 1) / (double)nraw);
            if (hidpi_decode_one(argv[start + i], sln, sln ? sln_entries[i] : 0u, work_root, &state) != 0) {
                fail_msg = "16-bit RAW development failed";
                goto cleanup;
            }
            bridge_progress(hi, "develop");
        }
        bridge_progress(0.64, "blend");
        writer = sl_hidpi_begin(tmp, width, height, format, &meta);
        if (!writer) { fail_msg = "cannot open 16-bit output"; goto cleanup; }
        emit_ctx.writer = writer;
        emit_ctx.pv = pv.img ? &pv : NULL;
        emit_ctx.height = height;
        emit_ctx.progress_lo = 0.64;
        emit_ctx.progress_hi = 0.97;
        render_fx = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)width);
        render_u16 = (uint16_t *)malloc(sizeof(uint16_t) * 3u * (size_t)width);
        if (!render_fx || !render_u16) { fail_msg = "out of memory for 16-bit development"; goto cleanup; }
        if (bfilm.active && bfilm.is_advanced && format == SL_HIDPI_TIFF16) {
            fx16s = sl_fx16_stream_new(width, height, &bfilm.fx, (uint32_t)seed,
                                       hidpi_emit_u16_cb, &emit_ctx);
            if (!fx16s) { fail_msg = "out of memory for 16-bit development"; goto cleanup; }
            film_stream_mem = sl_fx16_stream_peak_memory(fx16s);
        }
        for (i = 0; i < height; i++) {
            sl_expo_finalize(&expo_rows[i]);
            memcpy(render_fx, acc + (size_t)i * 3u * (size_t)width, sizeof(fx_t) * 3u * (size_t)width);
            sl_hidpi_render_row(&first_dev, render_fx, width, render_u16, srgb);
            if (g_have_lut) sl_lutf_apply_u16(&g_lut, render_u16, width);
            if (fx16s) {
                if (sl_fx16_stream_push(fx16s, i, render_u16, width) != 0 || emit_ctx.failed) {
                    fail_msg = "16-bit output encode failed";
                    goto cleanup;
                }
            } else {
                if (hidpi_emit_u16_cb(i, render_u16, width, &emit_ctx) != 0) {
                    fail_msg = "16-bit output encode failed";
                    goto cleanup;
                }
            }
        }
        if (fx16s) {
            if (sl_fx16_stream_finish(fx16s) != 0 || emit_ctx.failed) {
                fail_msg = "16-bit output encode failed";
                goto cleanup;
            }
            sl_fx16_stream_free(fx16s);
            fx16s = NULL;
        }
        if (!sl_hidpi_end(writer)) { writer = NULL; fail_msg = "16-bit output encode failed"; goto cleanup; }
        writer = NULL;
    }

    if (pv.img && bridge_pv_commit(&pv, preview) != 0) { fail_msg = "16-bit output encode failed"; goto cleanup; }
    if (!bu_commit_file(tmp, out)) { fail_msg = "16-bit output encode failed"; goto cleanup; }
    free(tmp);
    tmp = NULL;
    bridge_progress(1.0, "done");

    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"format\":", width, height);
    bridge_json_string(fmt_name);
    printf(",\"bits\":16,\"encoding\":\"%s\",\"color_space\":\"%s\","
           "\"fusion\":\"blend\",\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,"
           "\"frames\":%d,\"source_bits\":%d,\"linear_steps\":%d,"
           "\"white_balance\":{\"r\":%.6f,\"g\":%.6f,\"b\":%.6f,\"applied\":%d},"
           "\"exposure\":{\"seconds\":%.9f,\"fnumber\":%.6f,\"iso\":%d,\"bias_ev\":%.6f},"
           "\"memory\":{\"linear_frame\":%llu,\"row_buffers\":%llu,\"film_stream\":%llu,\"peak_rss\":%llu}}\n",
           srgb ? "srgb" : "linear",
           srgb ? "sRGB IEC61966-2.1" : "linear camera RGB (sRGB primaries, D65)",
           bfilm.active ? "advanced" : "none",
           (srgb && g_have_lut) ? 1 : 0,
           (srgb && bfilm.active) ? 1 : 0,
           nraw, meta.source_bits, 16,
           (double)meta.wb_r_q16 / 65536.0, (double)meta.wb_g_q16 / 65536.0,
           (double)meta.wb_b_q16 / 65536.0, srgb ? 1 : 0,
           exposure_seconds, fnumber, iso, bias_ev,
           (unsigned long long)(acc ? 3u * (size_t)npix * sizeof(fx_t) : 0u),
           (unsigned long long)((3u * (size_t)width * sizeof(uint16_t) * 3u) +
                                (3u * (size_t)width * sizeof(fx_t)) +
                                (3u * (size_t)width * sizeof(uint16_t))),
           (unsigned long long)film_stream_mem,
           (unsigned long long)bridge_peak_rss());

cleanup:
    if (fx16s) sl_fx16_stream_free(fx16s);
    if (writer) sl_hidpi_abort(writer);
    if (tmp) { remove(tmp); free(tmp); }
    bridge_pv_free(&pv);
    free(acc); free(expo_rows); free(render_fx); free(render_u16);
    for (i = 0; i < 3; i++) free(state.rowbuf[i]);
    free(state.linear); free(state.out_row);
    return fail_msg ? bridge_fail(fail_msg) : 0;
}

/* ---------- develop: 8-bit JPEG / TIFF ---------- */

typedef struct {
    sl_jpeg_encoder_t *jpeg;
    sl_tiff_writer_t *tiff;
    bridge_pv_t *pv;
    int height;
    int failed;
} dev8_emit_ctx_t;

static int dev8_emit_u8_cb(int y, const uint8_t *rgb, int width, void *user) {
    dev8_emit_ctx_t *ec = (dev8_emit_ctx_t *)user;
    if (!ec) return -1;
    if (ec->jpeg) {
        sl_jpeg_row(ec->jpeg, rgb);
    } else if (ec->tiff) {
        if (sl_tiff_row(ec->tiff, rgb) != 0) { ec->failed = 1; return -1; }
    } else {
        ec->failed = 1;
        return -1;
    }
    if (ec->pv) bridge_pv_accum8(ec->pv, y, rgb, width);
    if ((y & 31) == 0 || y + 1 == ec->height)
        bridge_progress(0.62 + 0.36 * ((double)(y + 1) / (double)ec->height), "encode");
    return 0;
}

int bridge_cmd_develop(int argc, char **argv) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *format = bridge_opt(argc, argv, "--format");
    const char *profile = bridge_opt(argc, argv, "--profile");
    const char *blend = bridge_opt(argc, argv, "--blend");
    const char *preview = bridge_opt(argc, argv, "--preview");
    const char *fusion = bridge_opt(argc, argv, "--fusion");
    const char *sln = bridge_opt(argc, argv, "--sln");
    const char *work_root = bridge_opt(argc, argv, "--work-root");
    int quality = bridge_opt_int(argc, argv, "--quality", 90);
    int seed = bridge_opt_int(argc, argv, "--seed", 1);
    int preview_w = bridge_opt_int(argc, argv, "--preview-max-w", 0);
    int preview_h = bridge_opt_int(argc, argv, "--preview-max-h", 0);
    double weight = bridge_opt_double(argc, argv, "--weight", 1.0);
    int start = bridge_positional_start(argc, argv);
    int nraw = argc - start;
    int i;
    sl_image *first = NULL, *result = NULL;
    fx_t *acc = NULL, *buf = NULL;
    sl_expo_t expo;
    int npix = 0;
    bridge_film_t bfilm;
    char ferr[256];
    char *tmp = NULL;
    char src_tmp[1200];
    int ok = 0;

    if (!out || !format || nraw <= 0)
        return bridge_fail("develop needs --out, --format and at least one source");
    if (strcmp(format, "jpeg") != 0 && strcmp(format, "tiff") != 0)
        return bridge_fail("format must be jpeg or tiff");
    if (quality < 1) quality = 1;
    if (quality > 100) quality = 100;
    if (bridge_validate_develop_sources(argc, argv, sln, out, preview, start, nraw) != 0)
        return 1;

    if (bridge_load_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0)
        return bridge_fail(ferr);

    if (fusion && strcmp(fusion, "denoise") == 0)
        return bridge_develop_sequence(argc, argv, sln, argv + start, nraw, SEQ_FUSION_DENOISE, &bfilm, seed);
    if (fusion && strcmp(fusion, "superres") == 0)
        return bridge_develop_sequence(argc, argv, sln, argv + start, nraw, SEQ_FUSION_SUPERRES, &bfilm, seed);
    if (fusion && strcmp(fusion, "hdr") == 0)
        return bridge_develop_hdr(argc, argv, sln, argv + start, nraw, format, &bfilm, seed);
    if (fusion && strcmp(fusion, "blend") != 0)
        return bridge_fail("fusion must be blend, denoise, superres or hdr");
    if (sln && !work_root) return bridge_fail("developing SLN entries needs --work-root");

    bridge_progress(0.01, "develop");
    for (i = 0; i < nraw; i++) {
        sl_image *img = NULL;
        const char *src = argv[start + i];
        double lo = 0.02 + 0.50 * ((double)i / (double)nraw);
        double hi = 0.02 + 0.50 * ((double)(i + 1) / (double)nraw);
        int rc;
        if (sln) {
            uint32_t entry;
            if (bridge_parse_entry(src, &entry) != 0) rc = -2;
            else {
                snprintf(src_tmp, sizeof src_tmp, "%s/blend-src-%u.cr2", work_root, entry);
                rc = bridge_extract_entry(sln, entry, src_tmp) != 0 ? -2 : 0;
                src = src_tmp;
            }
            if (rc == 0) {
                rc = bridge_develop_cr2_progress(src, &img, lo, hi);
                remove(src_tmp);
            }
        } else {
            rc = bridge_develop_cr2_progress(src, &img, lo, hi);
        }
        if (rc != 0) {
            if (first) sl_image_free(first);
            free(acc); free(buf);
            if (result) sl_image_free(result);
            return bridge_fail(rc == -2 ? "SLN entry failed its checksum or could not be extracted"
                                        : "CR2 development failed");
        }
        if (i == 0) {
            first = img;
            npix = first->w * first->h;
            if (nraw > 1) {
                acc = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)npix);
                buf = (fx_t *)malloc(sizeof(fx_t) * 3u * (size_t)npix);
                if (!acc || !buf) {
                    sl_image_free(first); free(acc); free(buf);
                    return bridge_fail("out of memory for exposure composite");
                }
                sl_expo_init(&expo, acc, npix, bridge_parse_blend(blend));
                if (expo.mode == SL_BLEND_WEIGHTED)
                    sl_expo_set_weight(&expo, bridge_fx_from_double(bridge_clampd(weight, 0.0, 1.0)));
                sl_expo_set_gain(&expo, expo.mode == SL_BLEND_ADD
                                            ? bridge_fx_from_double(bridge_clampd(weight, 0.0, 1.0)) : FX_ONE);
            }
        } else if (img->w != first->w || img->h != first->h) {
            sl_image_free(img); sl_image_free(first); free(acc); free(buf);
            return bridge_fail("exposures have different dimensions");
        }

        if (nraw > 1) {
            int px;
            for (px = 0; px < 3 * npix; px++) buf[px] = sl_srgb8_to_linear(img->data[px]);
            sl_expo_add_frame(&expo, buf);
            if (img != first) sl_image_free(img);
        }
    }

    if (nraw > 1) {
        int px;
        sl_expo_finalize(&expo);
        result = sl_image_new(first->w, first->h);
        if (!result) {
            sl_image_free(first); free(acc); free(buf);
            return bridge_fail("out of memory for composite");
        }
        for (px = 0; px < 3 * npix; px++) result->data[px] = sl_linear_to_srgb8(acc[px]);
        sl_image_free(first);
        free(acc); free(buf);
        acc = NULL; buf = NULL;
    } else {
        result = first;
    }
    bridge_progress(0.56, "composite");
    bridge_lut_image(result);

    tmp = bu_part_path(out);
    if (!tmp) { sl_image_free(result); return bridge_fail("out of memory"); }

    if (bfilm.active && bfilm.is_advanced) {
        bridge_pv_t pv;
        dev8_emit_ctx_t ec;
        sl_fx_stream_t *fxs = NULL;
        int is_jpeg = strcmp(format, "jpeg") == 0;
        memset(&pv, 0, sizeof pv);
        memset(&ec, 0, sizeof ec);
        if (bridge_pv_init(&pv, preview, result->w, result->h, preview_w, preview_h, 1) != 0) {
            free(tmp); sl_image_free(result);
            return bridge_fail("out of memory for output preview");
        }
        ec.pv = pv.img ? &pv : NULL;
        ec.height = result->h;
        if (is_jpeg) {
            ec.jpeg = sl_jpeg_begin(tmp, result->w, result->h, quality, NULL);
            if (!ec.jpeg) { bridge_pv_free(&pv); free(tmp); sl_image_free(result); return bridge_fail("cannot open JPEG output"); }
        } else {
            ec.tiff = sl_tiff_begin(tmp, result->w, result->h);
            if (!ec.tiff) { bridge_pv_free(&pv); free(tmp); sl_image_free(result); return bridge_fail("cannot open TIFF output"); }
        }
        fxs = sl_fx_stream_new(result->w, result->h, &bfilm.fx, (uint32_t)seed, dev8_emit_u8_cb, &ec);
        if (!fxs) {
            if (ec.jpeg) sl_jpeg_free(ec.jpeg);
            if (ec.tiff) sl_tiff_abort(ec.tiff);
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return bridge_fail("out of memory for advanced film stream");
        }
        bridge_progress(0.62, "film");
        ok = 1;
        for (i = 0; i < result->h; i++) {
            if (sl_fx_stream_push(fxs, i, result->data + (size_t)i * (size_t)result->w * 3u,
                                  result->w) != 0 || ec.failed) {
                ok = 0;
                break;
            }
        }
        if (ok && (sl_fx_stream_finish(fxs) != 0 || ec.failed)) ok = 0;
        sl_fx_stream_free(fxs);
        if (is_jpeg) {
            if (ok) ok = sl_jpeg_end(ec.jpeg);
            sl_jpeg_free(ec.jpeg);
        } else {
            if (ok) ok = sl_tiff_end(ec.tiff);
            else sl_tiff_abort(ec.tiff);
        }
        if (!ok) {
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return bridge_fail(is_jpeg ? "JPEG encode failed" : "TIFF encode failed");
        }
        if (pv.img && bridge_pv_commit(&pv, preview) != 0) {
            bridge_pv_free(&pv); remove(tmp); free(tmp); sl_image_free(result);
            return bridge_fail("cannot write output preview");
        }
        bridge_pv_free(&pv);
    } else {
        if (bfilm.active) {
            bridge_progress(0.62, "film");
            sl_film_render_image(&bfilm.legacy, result, (uint32_t)seed);
            bridge_progress(0.80, "film");
        }

        if (preview && strcmp(preview, "none") != 0) {
            int dw, dh;
            sl_image *small;
            bu_fit_dims(result->w, result->h, preview_w, preview_h, &dw, &dh);
            small = sl_image_new(dw, dh);
            if (!small) { free(tmp); sl_image_free(result); return bridge_fail("out of memory for output preview"); }
            bridge_progress(0.82, "preview");
            sl_preview_downscale_area(result, small);
            if (bu_write_ppm_atomic(small, preview) != 0) {
                sl_image_free(small); free(tmp); sl_image_free(result);
                return bridge_fail("cannot write output preview");
            }
            sl_image_free(small);
        }

        if (strcmp(format, "jpeg") == 0) {
            sl_jpeg_encoder_t *enc = sl_jpeg_begin(tmp, result->w, result->h, quality, NULL);
            if (!enc) { free(tmp); sl_image_free(result); return bridge_fail("cannot open JPEG output"); }
            bridge_progress(0.86, "encode");
            for (i = 0; i < result->h; i++) {
                sl_jpeg_row(enc, result->data + (size_t)i * (size_t)result->w * 3u);
                if ((i & 31) == 0 || i + 1 == result->h)
                    bridge_progress(0.86 + 0.12 * ((double)(i + 1) / (double)result->h), "encode");
            }
            ok = sl_jpeg_end(enc);
            sl_jpeg_free(enc);
            if (!ok) { remove(tmp); free(tmp); sl_image_free(result); return bridge_fail("JPEG encode failed"); }
        } else {
            sl_tiff_writer_t *tw = sl_tiff_begin(tmp, result->w, result->h);
            if (!tw) { free(tmp); sl_image_free(result); return bridge_fail("cannot open TIFF output"); }
            bridge_progress(0.86, "encode");
            for (i = 0; i < result->h; i++) {
                if (sl_tiff_row(tw, result->data + (size_t)i * (size_t)result->w * 3u) != 0) {
                    sl_tiff_abort(tw); remove(tmp); free(tmp); sl_image_free(result);
                    return bridge_fail("TIFF row write failed");
                }
                if ((i & 31) == 0 || i + 1 == result->h)
                    bridge_progress(0.86 + 0.12 * ((double)(i + 1) / (double)result->h), "encode");
            }
            ok = sl_tiff_end(tw);
            if (!ok) { remove(tmp); free(tmp); sl_image_free(result); return bridge_fail("TIFF encode failed"); }
        }
    }

    if (!bu_commit_file(tmp, out)) {
        remove(tmp); free(tmp); sl_image_free(result);
        return bridge_fail("cannot replace output file");
    }
    free(tmp);
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"frames\":%d,\"fusion\":\"blend\","
           "\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,\"format\":",
           result->w, result->h, nraw,
           bfilm.active ? (bfilm.is_advanced ? "advanced" : "legacy") : "none",
           g_have_lut ? 1 : 0, bfilm.active ? 1 : 0);
    bridge_json_string(format);
    printf("}\n");
    sl_image_free(result);
    return 0;
}
