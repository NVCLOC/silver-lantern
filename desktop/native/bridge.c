/* bridge.c - command-line bridge between the desktop darkroom UI and the
 * Silver Lantern photography engine.
 *
 * Thin CLI entrypoint + lightweight inspection/SLN/cache commands. Heavy
 * preview/sequence/HDR and 8/16-bit develop commands live in bridge_preview.c
 * and bridge_develop.c; shared CLI/film/calibration/preview helpers live in
 * bridge_common.c.
 *
 * Protocol:
 *   PROGRESS <0..1> <stage>   (stdout)
 *   OK <json>                 (stdout)
 *   ERR <message>             (stderr)
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "bridge_internal.h"

/* ---------- probe ---------- */
static int cmd_probe(int argc, char **argv) {
    sl_cr2_meta_t m;
    int w, h;
    if (argc < 3) return bridge_fail("probe needs a CR2 path");
    if (sl_cr2_parse_metadata(argv[2], &m) != 0 || !m.valid)
        return bridge_fail("not a readable CR2 file");
    if (bridge_cr2_dims(argv[2], &w, &h) != 0)
        return bridge_fail("CR2 dimensions unavailable");
    printf("OK {\"valid\":1,\"model\":");
    bridge_json_string(m.model);
    printf(",\"raw_width\":%d,\"raw_height\":%d,\"output_width\":%d,\"output_height\":%d,"
           "\"bits\":%d,\"components\":%d,\"raw_length\":%u,\"slices\":[%d,%d,%d],"
           "\"active_area\":[%d,%d,%d,%d]}\n",
           m.width, m.height, w, h, m.bits_per_sample,
           m.ljpeg.components > 0 ? m.ljpeg.components : 1,
           m.raw_length, m.slices[0], m.slices[1], m.slices[2],
           m.crop_l, m.crop_t, m.crop_w, m.crop_h);
    return 0;
}

/* ---------- profile ---------- */
static int cmd_profile(int argc, char **argv) {
    sl_profile_t p;
    sl_fx_params_t fx;
    if (argc < 3) return bridge_fail("profile needs a .film path");
    if (bridge_load_profile(argv[2], &p) != 0) return bridge_fail("cannot load film profile");
    sl_fx_from_profile(&fx, &p);
    printf("OK {\"name\":");
    bridge_json_string(p.name);
    printf(",\"push_pull\":%.6f,\"grain_intensity\":%.6f,\"grain_size\":%.6f,"
           "\"halation_intensity\":%.6f,\"halation_radius\":%.6f,\"bloom\":%.6f,"
           "\"saturation\":%.6f,\"contrast\":%.6f,\"shadow_lift\":%.6f,"
           "\"highlight_soft\":%.6f,\"chroma_nr\":%.6f,\"luma_nr\":%.6f,\"is_bw\":%d,"
           "\"toe\":%.6f,\"shoulder\":%.6f,\"pivot\":%.6f,\"hue_shift\":%.6f,"
           "\"grain_shadow_boost\":%.6f,\"grain_highlight_falloff\":%.6f,"
           "\"halation_threshold\":%.6f,\"halation_red_shift\":%.6f,"
           "\"bloom_radius\":%.6f,\"bloom_threshold\":%.6f,"
           "\"bloom_veil\":%.6f,\"bloom_veil_radius\":%.6f,\"bloom_veil_threshold\":%.6f,"
           "\"shadow_strength\":%.6f,\"highlight_strength\":%.6f,"
           "\"shadow_tint\":[%.6f,%.6f,%.6f],\"highlight_tint\":[%.6f,%.6f,%.6f]}\n",
           p.push_pull / 65536.0, p.grain_intensity / 65536.0, p.grain_size / 65536.0,
           p.halation_intensity / 65536.0, p.halation_radius / 65536.0, p.bloom / 65536.0,
           p.saturation / 65536.0, p.contrast / 65536.0, p.shadow_lift / 65536.0,
           p.highlight_soft / 65536.0, p.chroma_nr / 65536.0, p.luma_nr / 65536.0,
           p.is_bw,
           fx.toe / 65536.0, fx.shoulder / 65536.0, fx.pivot / 65536.0, fx.hue_shift / 65536.0,
           fx.grain_shadow_boost / 65536.0, fx.grain_highlight_falloff / 65536.0,
           fx.halation_threshold / 65536.0, fx.halation_red_shift / 65536.0,
           fx.bloom_radius / 65536.0, fx.bloom_threshold / 65536.0,
           fx.bloom_veil / 65536.0, fx.bloom_veil_radius / 65536.0, fx.bloom_veil_threshold / 65536.0,
           fx.shadow_strength / 65536.0, fx.highlight_strength / 65536.0,
           fx.shadow_tint[0] / 65536.0, fx.shadow_tint[1] / 65536.0, fx.shadow_tint[2] / 65536.0,
           fx.highlight_tint[0] / 65536.0, fx.highlight_tint[1] / 65536.0, fx.highlight_tint[2] / 65536.0);
    return 0;
}

/* ---------- thumb ---------- */
static int cmd_thumb(int argc, char **argv) {
    sl_image *src, *dst;
    int dw, dh;
    if (argc < 6) return bridge_fail("thumb needs <in.ppm> <out.ppm> <max_w> <max_h>");
    src = sl_image_read_ppm(argv[2]);
    if (!src) return bridge_fail("cannot read source PPM");
    bu_fit_dims(src->w, src->h, atoi(argv[4]), atoi(argv[5]), &dw, &dh);
    dst = sl_image_new(dw, dh);
    if (!dst) { sl_image_free(src); return bridge_fail("out of memory"); }
    sl_preview_downscale_area(src, dst);
    if (bu_write_ppm_atomic(dst, argv[3]) != 0) {
        sl_image_free(src); sl_image_free(dst); return bridge_fail("cannot write thumbnail");
    }
    sl_image_free(src);
    sl_image_free(dst);
    printf("OK {\"path\":");
    bridge_json_string(argv[3]);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

/* ---------- policy ---------- */
static int cmd_policy(int argc, char **argv) {
    int n;
    unsigned allowed, required;
    if (argc < 3) return bridge_fail("policy needs an exposure count");
    n = atoi(argv[2]);
    allowed = sl_seq_allowed(n);
    required = sl_seq_required(n);
    printf("OK {\"n\":%d,\"camera_max\":%d,\"sln_min\":%d,\"sln_max\":%d,"
           "\"desktop_max\":%d,\"desktop\":%d,\"camera\":%d,\"sln\":%d,\"required\":%s}\n",
           n, SL_SEQ_CAMERA_MAX_EXPOSURES, SL_SEQ_SLN_MIN_EXPOSURES, SL_SEQ_SLN_MAX_EXPOSURES,
           SL_DESKTOP_MAX_EXPOSURES, (n >= 1 && n <= SL_DESKTOP_MAX_EXPOSURES) ? 1 : 0,
           (allowed & SL_SEQ_OUT_CAMERA_DEVELOP) ? 1 : 0, (allowed & SL_SEQ_OUT_SLN_EXPORT) ? 1 : 0,
           required == SL_SEQ_OUT_SLN_EXPORT ? "\"sln\"" : "null");
    return 0;
}

/* ---------- gpu-probe ---------- */
static int cmd_gpu_probe(int argc, char **argv) {
    (void)argc;
    (void)argv;
    printf("OK ");
    if (sr_gpu_probe_json(stdout) != 0) return bridge_fail("cannot render the GPU probe");
    printf("\n");
    return 0;
}

/* ---------- sln-info / sln-export / sln-recover ---------- */
static void meta_field(const char *meta, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    const char *p = meta;
    out[0] = 0;
    while (p && *p) {
        if (strncmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t i = 0;
            p += klen + 1;
            while (p[i] && p[i] != '\n' && i + 1 < cap) { out[i] = p[i]; i++; }
            out[i] = 0;
            return;
        }
        p = strchr(p, '\n');
        if (p) p++;
    }
}

static int cmd_sln_info(int argc, char **argv) {
    static sln_index_t idx;
    char meta[SLN_MAX_META_BYTES + 1], name[512], model[128];
    uint32_t i;
    int st, k;
    if (argc < 3) return bridge_fail("sln-info needs an .sln path");
    bridge_progress(0.05, "verify");
    memset(&idx, 0, sizeof idx);
    st = sln_validate(argv[2], &idx);
    if (st == SLN_IO) return bridge_fail("cannot read the SLN container");
    printf("OK {\"path\":");
    bridge_json_string(argv[2]);
    printf(",\"status\":\"%s\",\"count\":%u,\"recoverable\":%u,\"corrupt\":%u,\"entries\":[",
           bridge_sln_status_text(st), st == SLN_OK ? idx.count : 0u, idx.recoverable, idx.corrupt);
    if (st == SLN_OK) {
        for (i = 0; i < idx.count; i++) {
            const sln_entry_t *e = &idx.entries[i];
            name[0] = model[0] = 0;
            if (sln_read_metadata(argv[2], e->index, meta, sizeof meta) == SLN_OK) {
                meta_field(meta, "original_name", name, sizeof name);
                meta_field(meta, "model", model, sizeof model);
            }
            printf("%s{\"index\":%u,\"size\":%llu,\"offset\":%llu,\"sha256\":\"", i ? "," : "",
                   e->index, (unsigned long long)e->data_len,
                   (unsigned long long)(e->record_offset + SLN_RECORD_HEADER + e->meta_len));
            for (k = 0; k < 32; k++) printf("%02x", e->sha_data[k]);
            printf("\",\"name\":");
            bridge_json_string(name);
            printf(",\"model\":");
            bridge_json_string(model);
            printf("}");
        }
    }
    printf("]}\n");
    return 0;
}

static int cmd_sln_export(int argc, char **argv) {
    const char *out = bridge_opt(argc, argv, "--out");
    int start = bridge_positional_start(argc, argv);
    int n = argc - start, i, st;
    static sln_writer_t w;
    static sln_index_t idx;
    char *part;
    char msg[1400];

    if (!out) return bridge_fail("sln-export needs --out and the CR2 exposures");
    st = sl_seq_check(n, SL_SEQ_OUT_SLN_EXPORT);
    if (st != SL_SEQ_OK) return bridge_fail(sl_seq_error_text(st));
    for (i = 0; i < n; i++) {
        if (bridge_output_aliases_source(out, argv[start + i]))
            return bridge_fail("the SLN container would replace one of its own exposures");
        if (!sln_is_cr2_file(argv[start + i])) {
            snprintf(msg, sizeof msg, "not a CR2 file: %s", argv[start + i]);
            return bridge_fail(msg);
        }
    }
    part = bu_part_path(out);
    if (!part) return bridge_fail("out of memory");
    if (sln_write_begin(&w, part) != SLN_OK) { free(part); return bridge_fail("cannot create the SLN container"); }
    for (i = 0; i < n; i++) {
        st = sln_write_add(&w, argv[start + i]);
        if (st != SLN_OK) {
            sln_write_abort(&w);
            free(part);
            snprintf(msg, sizeof msg, "cannot add %s to the container (%s)", argv[start + i],
                     bridge_sln_status_text(st));
            return bridge_fail(msg);
        }
        bridge_progress(0.02 + 0.80 * (double)(i + 1) / (double)n, "export");
    }
    if (sln_write_finalize(&w) != SLN_OK) { remove(part); free(part); return bridge_fail("cannot finalize the SLN container"); }
    bridge_progress(0.84, "verify");
    if (sln_validate(part, &idx) != SLN_OK || idx.count != (uint32_t)n) {
        remove(part); free(part); return bridge_fail("the written container failed verification");
    }
    if (!bu_commit_file(part, out)) { remove(part); free(part); return bridge_fail("cannot replace output file"); }
    free(part);
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"count\":%d,\"verified\":1}\n", n);
    return 0;
}

static int cmd_sln_recover(int argc, char **argv) {
    static sln_index_t idx;
    char *part;
    int st;
    if (argc < 4) return bridge_fail("sln-recover needs <in.sln> <out.sln>");
    if (bridge_output_aliases_source(argv[3], argv[2]))
        return bridge_fail("recover into a new file; the damaged container is kept");
    part = bu_part_path(argv[3]);
    if (!part) return bridge_fail("out of memory");
    bridge_progress(0.05, "recover");
    st = sln_recover(argv[2], part);
    if (st != SLN_OK) {
        remove(part); free(part);
        return bridge_fail("nothing recoverable: fewer than two intact exposures, or the container is already complete");
    }
    bridge_progress(0.70, "verify");
    if (sln_validate(part, &idx) != SLN_OK) {
        remove(part); free(part); return bridge_fail("the recovered container failed verification");
    }
    if (!bu_commit_file(part, argv[3])) {
        remove(part); free(part); return bridge_fail("cannot replace output file");
    }
    free(part);
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(argv[3]);
    printf(",\"count\":%u}\n", idx.count);
    return 0;
}

/* ---------- cache ---------- */
static int cmd_cache(int argc, char **argv) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *sln = bridge_opt(argc, argv, "--sln");
    const char *path;
    int maxw = bridge_opt_int(argc, argv, "--max-w", 0);
    int maxh = bridge_opt_int(argc, argv, "--max-h", 0);
    int start = bridge_positional_start(argc, argv);
    sl_image *full = NULL, *small = NULL;
    char *tmp = NULL;
    uint32_t entry;
    int dw, dh, rc;
    if (!out) return bridge_fail("cache needs --out");
    if (!sln && start >= argc) return bridge_fail("cache needs --out and a CR2 path");
    if (bridge_output_aliases_source(out, sln ? sln : argv[start]))
        return bridge_fail("the cache file would replace its own source");
    bridge_progress(0.01, "open");
    if (sln) {
        if (bridge_parse_entry(bridge_opt(argc, argv, "--entry"), &entry) != 0)
            return bridge_fail("cache --sln needs --entry <n>");
        tmp = (char *)malloc(strlen(out) + 10);
        if (!tmp) return bridge_fail("out of memory");
        sprintf(tmp, "%s.part.cr2", out);
        if (bridge_extract_entry(sln, entry, tmp) != 0) {
            free(tmp);
            return bridge_fail("SLN entry failed its checksum or could not be extracted");
        }
        path = tmp;
    } else {
        path = argv[start];
    }
    rc = bridge_develop_cr2_progress(path, &full, 0.02, 0.90);
    if (tmp) { remove(tmp); free(tmp); }
    if (rc != 0) return bridge_fail("CR2 development failed");
    bu_fit_dims(full->w, full->h, maxw, maxh, &dw, &dh);
    small = sl_image_new(dw, dh);
    if (!small) { sl_image_free(full); return bridge_fail("out of memory"); }
    bridge_progress(0.93, "downscale");
    sl_preview_downscale_area(full, small);
    sl_image_free(full);
    bridge_progress(0.97, "write");
    if (bu_write_ppm_atomic(small, out) != 0) {
        sl_image_free(small);
        return bridge_fail("cannot write cache");
    }
    sl_image_free(small);
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d}\n", dw, dh);
    return 0;
}

int main(int argc, char **argv) {
    char cal_err[160];
    g_cancel = 0;
    bridge_install_cancel_handlers();
    sl_color_init();
    if (bridge_parse_calibration(argc, argv, cal_err, sizeof cal_err) != 0)
        return bridge_fail(cal_err);
    if (bridge_opt(argc, argv, "--lut")) {
        if (sl_lutf_load(&g_lut, bridge_opt(argc, argv, "--lut")) != 0)
            return bridge_fail("cannot load the LUT (.cube or .sl3d; declared colour spaces must be sRGB)");
        g_have_lut = 1;
    }
    if (argc < 2)
        return bridge_fail("usage: darkroom_bridge <probe|profile|thumb|policy|gpu-probe|sln-info|sln-export|"
                           "sln-recover|cache|preview|develop|develop16> ...");
    if (strcmp(argv[1], "probe") == 0) return cmd_probe(argc, argv);
    if (strcmp(argv[1], "profile") == 0) return cmd_profile(argc, argv);
    if (strcmp(argv[1], "thumb") == 0) return cmd_thumb(argc, argv);
    if (strcmp(argv[1], "policy") == 0) return cmd_policy(argc, argv);
    if (strcmp(argv[1], "gpu-probe") == 0) return cmd_gpu_probe(argc, argv);
    if (strcmp(argv[1], "sln-info") == 0) return cmd_sln_info(argc, argv);
    if (strcmp(argv[1], "sln-export") == 0) return cmd_sln_export(argc, argv);
    if (strcmp(argv[1], "sln-recover") == 0) return cmd_sln_recover(argc, argv);
    if (strcmp(argv[1], "cache") == 0) return cmd_cache(argc, argv);
    if (strcmp(argv[1], "preview") == 0) return bridge_cmd_preview(argc, argv);
    if (strcmp(argv[1], "develop") == 0) return bridge_cmd_develop(argc, argv);
    if (strcmp(argv[1], "develop16") == 0) return bridge_cmd_develop16(argc, argv);
    return bridge_fail("unknown command");
}
