/* bridge_preview.c - preview, multi-frame sequence (denoise/SR), and HDR
 * command handlers for the desktop darkroom bridge.
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "bridge_internal.h"

static const char *preview_reg_reason(const sl_preview_frame_reg_t *r) {
    if (!r || r->used) return NULL;
    if (r->confidence < 450) return "low registration confidence";
    if (r->motion_milli > 250) return "too much local motion";
    return "too little texture to register";
}

static int write_preview_optional(const sl_image *img, const char *path) {
    if (!path) return 0;
    return bu_write_ppm_atomic(img, path) == 0 ? 0 : -1;
}

int bridge_cmd_preview(int argc, char **argv) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *before = bridge_opt(argc, argv, "--before");
    const char *mask_path = bridge_opt(argc, argv, "--mask");
    const char *profile = bridge_opt(argc, argv, "--profile");
    const char *blend = bridge_opt(argc, argv, "--blend");
    const char *fusion = bridge_opt(argc, argv, "--fusion");
    const char *reg_cache = bridge_opt(argc, argv, "--reg-cache");
    const char *exp_csv = bridge_opt(argc, argv, "--exposures");
    int maxw = bridge_opt_int(argc, argv, "--max-w", 0);
    int maxh = bridge_opt_int(argc, argv, "--max-h", 0);
    int seed = bridge_opt_int(argc, argv, "--seed", 1);
    int reference = bridge_opt_int(argc, argv, "--reference", 0);
    int reg_max = bridge_opt_int(argc, argv, "--reg-max-dim", 640);
    double weight = bridge_opt_double(argc, argv, "--weight", 1.0);
    sl_hdr_tonemap_t hdr_tm = SL_HDR_TONEMAP_REINHARD;
    double hdr_ev = bridge_clampd(bridge_opt_double(argc, argv, "--hdr-exposure", 0.0), -6.0, 6.0);
    double hdr_white = bridge_clampd(bridge_opt_double(argc, argv, "--hdr-white", 4.0), 0.25, 64.0);
    int hdr_deghost = bridge_opt_int(argc, argv, "--hdr-deghost", 1) != 0;
    sl_image **frames = NULL, **scaled = NULL;
    sl_image *work = NULL, *before_work = NULL, *dst = NULL;
    sl_image *before_img = NULL, *mask_img = NULL;
    double *exposures = NULL;
    sl_preview_regs_t regs;
    sl_hdr_stats_t hstats;
    int n = 0, ww = 0, wh = 0, dw = 0, dh = 0, i, rc = 0;
    int is_hdr = fusion != NULL && strcmp(fusion, "hdr") == 0;
    int registered = fusion != NULL &&
                     (strcmp(fusion, "denoise") == 0 || strcmp(fusion, "superres") == 0 || is_hdr);
    int frames_used = 0, cached = 0;
    bridge_film_t bfilm;
    char ferr[256];
    const char *errmsg = NULL;

    sl_preview_regs_init(&regs);
    memset(&hstats, 0, sizeof hstats);
    memset(&bfilm, 0, sizeof bfilm);
    if (!out) return bridge_fail("preview needs --out");
    if (fusion && strcmp(fusion, "blend") != 0 && strcmp(fusion, "denoise") != 0 &&
        strcmp(fusion, "superres") != 0 && strcmp(fusion, "hdr") != 0)
        return bridge_fail("preview --fusion must be blend, denoise, superres or hdr");
    if (bridge_parse_hdr_tonemap(bridge_opt(argc, argv, "--hdr-tonemap"), &hdr_tm) != 0)
        return bridge_fail("--hdr-tonemap must be reinhard, filmic or linear");
    frames = bridge_read_ppms(argc, argv, &n);
    if (!frames || n <= 0) {
        bridge_free_ppms(frames, n);
        return bridge_fail("preview needs one or more cached PPM exposures");
    }
    ww = frames[0]->w;
    wh = frames[0]->h;
    bu_fit_dims(ww, wh, maxw, maxh, &dw, &dh);
    work = sl_image_new(ww, wh);
    if (!work) { bridge_free_ppms(frames, n); return bridge_fail("out of memory"); }

    scaled = (sl_image **)calloc((size_t)n, sizeof(*scaled));
    if (!scaled) { bridge_free_ppms(frames, n); sl_image_free(work); return bridge_fail("out of memory"); }
    for (i = 0; i < n; i++) {
        if (frames[i]->w == ww && frames[i]->h == wh) {
            scaled[i] = frames[i];
        } else {
            scaled[i] = sl_image_new(ww, wh);
            if (!scaled[i]) { errmsg = "out of memory for preview proxies"; goto done; }
            sl_preview_downscale_area(frames[i], scaled[i]);
        }
    }

    if (bridge_load_film(argc, argv, profile, &bfilm, ferr, sizeof ferr) != 0) {
        errmsg = ferr;
        goto done;
    }

    if (is_hdr) {
        if (n < SL_HDR_MIN_FRAMES) { errmsg = "HDR preview needs at least two exposures"; goto done; }
        exposures = (double *)calloc((size_t)n, sizeof(double));
        if (!exposures) { errmsg = "out of memory"; goto done; }
        if (exp_csv) {
            int ref_i = reference < 0 ? 0 : (reference >= n ? n - 1 : reference);
            double ref_v;
            if (bridge_parse_exposures_csv(exp_csv, n, exposures, ferr, sizeof ferr) != 0) {
                errmsg = ferr;
                goto done;
            }
            ref_v = exposures[ref_i];
            for (i = 0; i < n; i++) exposures[i] = (i == ref_i) ? 1.0 : (exposures[i] / ref_v);
        } else {
            for (i = 0; i < n; i++) exposures[i] = 1.0;
        }
    }

    if (registered) {
        if (n < 2) { errmsg = "registered preview needs at least two exposures"; goto done; }
        bridge_progress(0.35, "register");
        if (sl_preview_register_ex(scaled, n, reference, reg_max, is_hdr ? exposures : NULL,
                                   reg_cache, &regs, NULL, 0) != 0) {
            errmsg = "preview registration failed";
            goto done;
        }
        frames_used = regs.frames_used;
        cached = regs.cached;
        if (frames_used < 2) {
            static char reg_err[512];
            int j, at = 0;
            at += snprintf(reg_err + at, sizeof(reg_err) - (size_t)at,
                           "registration accepted %d of %d exposures; at least two are needed",
                           frames_used, n);
            for (j = 0; j < n && at < (int)sizeof(reg_err); j++) {
                const char *why = preview_reg_reason(&regs.frames[j]);
                if (!why) continue;
                at += snprintf(reg_err + at, sizeof(reg_err) - (size_t)at,
                               " (#%d: %s, confidence %d, motion %d)",
                               j + 1, why, regs.frames[j].confidence,
                               regs.frames[j].motion_milli);
            }
            errmsg = reg_err;
            goto done;
        }
        if (mask_path) {
            mask_img = sl_image_new(ww, wh);
            if (!mask_img) { errmsg = "out of memory for the motion mask"; goto done; }
        }
        bridge_progress(0.68, is_hdr ? "hdr" : "composite");
        if (is_hdr) {
            rc = sl_preview_composite_hdr(work, scaled, &regs, exposures,
                                          hdr_tm, hdr_ev, hdr_white, hdr_deghost,
                                          mask_img, &hstats);
        } else {
            rc = sl_preview_composite_registered(work, scaled, &regs, mask_img);
        }
    } else {
        bridge_progress(0.68, "composite");
        rc = sl_preview_composite(work, scaled, n, bridge_parse_blend(blend),
                                  bridge_fx_from_double(bridge_clampd(weight, 0.0, 1.0)));
        frames_used = n;
    }
    if (rc != 0) { errmsg = "preview render failed"; goto done; }

    if (before) {
        before_work = sl_image_clone(work);
        if (!before_work) { errmsg = "out of memory for the before image"; goto done; }
    }
    bridge_lut_image(work);
    if (bfilm.active) {
        bridge_progress(0.80, "film");
        if (bfilm.is_advanced) {
            if (sl_fx_render_inplace(work, &bfilm.fxp, (uint32_t)seed) != 0) {
                errmsg = "advanced film render failed";
                goto done;
            }
        } else {
            sl_preview_apply_film(work, &bfilm.legacy, (uint32_t)seed);
        }
    }

    if (dw == ww && dh == wh) {
        dst = work;
        work = NULL;
    } else {
        dst = sl_image_new(dw, dh);
        if (!dst) { errmsg = "out of memory for the preview image"; goto done; }
        sl_preview_downscale_area(work, dst);
    }
    if (before_work) {
        if (dw == ww && dh == wh) {
            before_img = before_work;
            before_work = NULL;
        } else {
            before_img = sl_image_new(dw, dh);
            if (!before_img) { errmsg = "out of memory for the before preview"; goto done; }
            sl_preview_downscale_area(before_work, before_img);
        }
    }

    bridge_progress(0.92, "write");
    if (before && write_preview_optional(before_img, before) != 0) {
        errmsg = "cannot write before preview";
        goto done;
    }
    if (mask_path && mask_img && write_preview_optional(mask_img, mask_path) != 0) {
        errmsg = "cannot write motion mask";
        goto done;
    }
    if (bu_write_ppm_atomic(dst, out) != 0) {
        errmsg = "cannot write preview";
        goto done;
    }

done:
    if (scaled) {
        for (i = 0; i < n; i++) if (scaled[i] && scaled[i] != frames[i]) sl_image_free(scaled[i]);
    }
    free(scaled);
    free(exposures);
    bridge_free_ppms(frames, n);
    sl_image_free(work);
    sl_image_free(before_work);
    sl_image_free(before_img);
    sl_image_free(mask_img);
    sl_image_free(dst);
    if (errmsg) {
        sl_preview_regs_free(&regs);
        return bridge_fail(errmsg);
    }

    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"work_width\":%d,\"work_height\":%d,"
           "\"frames\":%d,\"frames_used\":%d,\"fusion\":\"%s\","
           "\"film_engine\":\"%s\",\"registered\":%d,\"cached\":%d,\"before\":",
           dw, dh, ww, wh, n, frames_used, fusion ? fusion : "blend",
           bfilm.active ? (bfilm.is_advanced ? "advanced" : "legacy") : "none",
           registered, cached);
    if (before) bridge_json_string(before); else printf("null");
    printf(",\"mask\":");
    if (mask_path) bridge_json_string(mask_path); else printf("null");
    if (is_hdr) {
        printf(",\"hdr\":{\"tonemap\":\"%s\",\"exposure_ev\":%.6f,\"white\":%.6f,"
               "\"deghost\":%d,\"samples\":%llu,\"saturated\":%llu,\"rejected\":%llu}",
               bridge_hdr_tonemap_name(hdr_tm), hdr_ev, hdr_white, hdr_deghost,
               hstats.samples, hstats.saturated, hstats.rejected);
    }
    printf(",\"registration\":[");
    for (i = 0; i < (registered ? regs.n : 0); i++) {
        const sl_preview_frame_reg_t *r = &regs.frames[i];
        const char *reason = preview_reg_reason(r);
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"dx\":%.4f,\"dy\":%.4f,"
               "\"rotation_deg\":%.5f,\"confidence\":%d,\"motion\":%d,"
               "\"moving_tiles\":%d,\"reason\":",
               i ? "," : "", i, r->used, r->is_reference, r->tx, r->ty,
               r->theta * 180.0 / 3.14159265358979323846, r->confidence,
               r->motion_milli, r->ntiles);
        if (reason) bridge_json_string(reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    sl_preview_regs_free(&regs);
    return 0;
}

static int parse_scale(const char *s, sl_sr_scale *out) {
    if (!s || strcmp(s, "native") == 0 || strcmp(s, "1x") == 0) { *out = SL_SR_NATIVE; return 0; }
    if (strcmp(s, "1.5x") == 0) { *out = SL_SR_1_5X; return 0; }
    if (strcmp(s, "2x") == 0) { *out = SL_SR_2X; return 0; }
    if (strcmp(s, "3x") == 0) { *out = SL_SR_3X_EXPERIMENTAL; return 0; }
    return -1;
}

int bridge_develop_sequence(int argc, char **argv, const char *sln, char **sources, int n,
                            seq_fusion_t fusion, const bridge_film_t *bfilm, int seed) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *format = bridge_opt(argc, argv, "--format");
    const char *preview = bridge_opt(argc, argv, "--preview");
    const char *work_root = bridge_opt(argc, argv, "--work-root");
    seq_job_t job;
    seq_report_t rep;
    uint32_t entries[SLN_MAX_EXPOSURES];
    char err[512];
    int i, rc;

    memset(&job, 0, sizeof job);
    if (!work_root) return bridge_fail("sequence development needs --work-root");
    if (parse_scale(bridge_opt(argc, argv, "--sr-scale"), &job.scale) != 0)
        return bridge_fail("unknown --sr-scale");
    if (sln) {
        for (i = 0; i < n; i++)
            if (bridge_parse_entry(sources[i], &entries[i]) != 0)
                return bridge_fail("SLN sources are entry numbers");
        job.sln_path = sln;
        job.sln_entries = entries;
    } else {
        job.cr2_paths = (const char *const *)sources;
        job.camera = bridge_opt_int(argc, argv, "--camera-policy", 0) == 1;
    }
    job.cal = &g_cal;
    job.n = n;
    job.reference = bridge_opt_int(argc, argv, "--reference", 0);
    job.fusion = fusion;
    job.allow_3x = bridge_opt_int(argc, argv, "--allow-3x", 0) == 1;
    job.mf_hot_repair = bridge_opt_int(argc, argv, "--hot-repair", 1) != 0;
    job.ram_budget = (size_t)bridge_clampd(bridge_opt_double(argc, argv, "--ram-budget-mb", 512.0),
                                           16.0, 65536.0) * 1024u * 1024u;
    job.sr_backend = SL_SR_BACKEND_AUTO;
    {
        int backend = SL_SR_BACKEND_AUTO;
        const char *name = bridge_opt(argc, argv, "--sr-backend");
        if (sr_gpu_parse_backend(name, &backend) != 0)
            return bridge_fail("--sr-backend must be auto, cpu or vulkan");
        job.sr_backend = (sl_sr_backend)backend;
    }
    job.sr_gpu_index = bridge_opt_int(argc, argv, "--sr-gpu", -1);
    if (job.sr_gpu_index < -1) return bridge_fail("--sr-gpu must be -1 (auto) or a device index");
    job.vram_budget = (size_t)bridge_clampd(bridge_opt_double(argc, argv, "--vram-budget-mb", 256.0),
                                            1.0, 65536.0) * 1024u * 1024u;
    job.cancel = &g_cancel;
    job.reg_downsample = bridge_opt_int(argc, argv, "--reg-downsample", 2);
    job.work_root = work_root;
    job.keep_work = bridge_opt_int(argc, argv, "--keep-work", 0) == 1;
    if (bfilm && bfilm->active) {
        if (bfilm->is_advanced) job.fx = &bfilm->fx;
        else job.film = &bfilm->legacy;
    }
    job.lut = g_have_lut ? &g_lut : NULL;
    job.seed = (uint32_t)seed;
    job.out_path = out;
    job.format = format;
    job.quality = (int)bridge_clampd(bridge_opt_int(argc, argv, "--quality", 90), 1, 100);
    job.preview_path = (preview && strcmp(preview, "none") != 0) ? preview : NULL;
    job.preview_w = bridge_opt_int(argc, argv, "--preview-max-w", 0);
    job.preview_h = bridge_opt_int(argc, argv, "--preview-max-h", 0);
    job.progress = bridge_progress;

    rc = seq_run(&job, &rep, err, sizeof err);
    if (rc != 0) {
        seq_report_free(&rep);
        return bridge_fail(err[0] ? err : "sequence development failed");
    }
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"input_width\":%d,\"input_height\":%d,\"frames\":%d,"
           "\"frames_used\":%d,\"format\":", rep.out_w, rep.out_h, rep.width, rep.height, n,
           rep.frames_used);
    bridge_json_string(format);
    printf(",\"fusion\":\"%s\",\"film_engine\":\"%s\",\"bands\":%d,\"bands_resumed\":%d,\"bands_rendered\":%d,"
           "\"signature\":\"%016llx\",\"noise_sigma\":%.6f",
           fusion == SEQ_FUSION_DENOISE ? "denoise" : "superres",
           (bfilm && bfilm->active) ? (bfilm->is_advanced ? "advanced" : "legacy") : "none",
           rep.bands_total,
           rep.bands_resumed, rep.bands_rendered, (unsigned long long)rep.signature,
           rep.mf_noise_sigma);
    if (fusion == SEQ_FUSION_SUPERRES) {
        printf(",\"sr_backend\":{\"requested\":");
        bridge_json_string(rep.sr_backend_requested);
        printf(",\"used\":");
        bridge_json_string(rep.sr_backend[0] ? rep.sr_backend : "unknown");
        printf(",\"device\":");
        bridge_json_string(rep.sr_device);
        printf(",\"device_type\":");
        bridge_json_string(rep.sr_device_type);
        printf(",\"device_peak_bytes\":%llu,\"device_heap_bytes\":%llu,"
               "\"budget_bytes\":%llu,\"transfer_bytes\":%llu,"
               "\"transfer_seconds\":%.6f,\"fallback_reason\":",
               (unsigned long long)rep.sr_device_peak,
               (unsigned long long)rep.sr_device_heap,
               (unsigned long long)rep.sr_device_budget,
               (unsigned long long)rep.sr_transfer_bytes,
               rep.sr_transfer_seconds);
        bridge_json_string(rep.sr_backend_reason);
        printf("}");
    }
    printf(",\"memory\":{\"budget\":%llu,"
           "\"frame_window\":%llu,\"registration\":%llu,\"fusion\":%llu,\"output_window\":%llu,"
           "\"film\":%llu,\"develop_peak\":%llu,\"peak_rss\":%llu},\"registration\":[",
           (unsigned long long)job.ram_budget,
           (unsigned long long)rep.mem_frame_window, (unsigned long long)rep.mem_registration,
           (unsigned long long)rep.mem_fusion, (unsigned long long)rep.mem_output_window,
           (unsigned long long)rep.mem_film, (unsigned long long)rep.mem_develop_peak,
           (unsigned long long)rep.peak_rss);
    for (i = 0; i < rep.nregs; i++) {
        const seq_frame_reg_t *r = &rep.regs[i];
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"dx\":%.4f,\"dy\":%.4f,"
               "\"rotation_deg\":%.5f,\"confidence\":%d,\"motion\":%d,\"warp\":%d,\"reason\":",
               i ? "," : "", i, r->used, r->is_reference, r->tx, r->ty,
               r->theta * 180.0 / 3.14159265358979323846, r->confidence, r->motion_milli, r->warp);
        if (r->reason) bridge_json_string(r->reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    seq_report_free(&rep);
    return 0;
}

int bridge_develop_hdr(int argc, char **argv, const char *sln, char **sources, int n,
                       const char *format, const bridge_film_t *bfilm, int seed) {
    const char *out = bridge_opt(argc, argv, "--out");
    const char *preview = bridge_opt(argc, argv, "--preview");
    const char *work_root = bridge_opt(argc, argv, "--work-root");
    const char *exp_csv = bridge_opt(argc, argv, "--exposures");
    hdr_seq_job_t job;
    hdr_seq_report_t rep;
    uint32_t entries[SLN_MAX_EXPOSURES];
    double explicit_exp[SL_HDR_MAX_FRAMES];
    char err[512];
    int i, rc, is_16, is_dng;

    memset(&job, 0, sizeof job);
    if (!work_root) return bridge_fail("HDR development needs --work-root");
    if (n < SL_HDR_MIN_FRAMES || n > SL_HDR_MAX_FRAMES)
        return bridge_fail("HDR reconstruction requires 2..64 exposures");
    if (bridge_parse_hdr_tonemap(bridge_opt(argc, argv, "--hdr-tonemap"), &job.tonemap) != 0)
        return bridge_fail("--hdr-tonemap must be reinhard, filmic or linear");
    if (exp_csv) {
        if (bridge_parse_exposures_csv(exp_csv, n, explicit_exp, err, sizeof err) != 0)
            return bridge_fail(err);
        job.explicit_exposures = explicit_exp;
    }
    if (sln) {
        for (i = 0; i < n; i++)
            if (bridge_parse_entry(sources[i], &entries[i]) != 0)
                return bridge_fail("SLN sources are entry numbers");
        job.sln_path = sln;
        job.sln_entries = entries;
    } else {
        job.cr2_paths = (const char *const *)sources;
        job.camera = bridge_opt_int(argc, argv, "--camera-policy", 0) == 1;
    }
    job.cal = &g_cal;
    job.n = n;
    job.reference = bridge_opt(argc, argv, "--reference") ? bridge_opt_int(argc, argv, "--reference", 0) : -1;
    job.tonemap_exposure_ev = bridge_clampd(bridge_opt_double(argc, argv, "--hdr-exposure", 0.0), -6.0, 6.0);
    job.tonemap_white = bridge_clampd(bridge_opt_double(argc, argv, "--hdr-white", 4.0), 0.25, 64.0);
    job.enable_deghost = bridge_opt_int(argc, argv, "--hdr-deghost", 1) != 0;
    job.enable_motion_tiles = 1;
    job.ram_budget = (size_t)bridge_clampd(bridge_opt_double(argc, argv, "--ram-budget-mb", 512.0),
                                           16.0, 65536.0) * 1024u * 1024u;
    job.reg_downsample = bridge_opt_int(argc, argv, "--reg-downsample", 2);
    job.work_root = work_root;
    job.lut = g_have_lut ? &g_lut : NULL;
    if (bfilm && bfilm->active) {
        if (bfilm->is_advanced) job.fx = &bfilm->fx;
        else job.legacy_film = &bfilm->legacy;
    }
    job.seed = (uint32_t)seed;
    job.push_ev = bridge_clampd(bridge_opt_double(argc, argv, "--push", 0.0), -4.0, 4.0);
    job.out_path = out;
    job.format = format;
    job.quality = (int)bridge_clampd(bridge_opt_int(argc, argv, "--quality", 92), 1, 100);
    job.preview_path = (preview && strcmp(preview, "none") != 0) ? preview : NULL;
    job.preview_w = bridge_opt_int(argc, argv, "--preview-max-w", 0);
    job.preview_h = bridge_opt_int(argc, argv, "--preview-max-h", 0);
    job.progress = bridge_progress;

    rc = hdr_seq_run(&job, &rep, err, sizeof err);
    if (rc != 0) {
        hdr_seq_report_free(&rep);
        return bridge_fail(err[0] ? err : "HDR development failed");
    }
    is_dng = strcmp(format, "dng") == 0;
    is_16 = is_dng || strcmp(format, "tiff16") == 0;
    bridge_progress(1.0, "done");
    printf("OK {\"path\":");
    bridge_json_string(out);
    printf(",\"width\":%d,\"height\":%d,\"input_width\":%d,\"input_height\":%d,"
           "\"frames\":%d,\"frames_used\":%d,\"reference\":%d,\"format\":",
           rep.width, rep.height, rep.width, rep.height, n, rep.frames_used, rep.reference);
    bridge_json_string(format);
    printf(",\"bits\":%d,\"encoding\":\"%s\",\"color_space\":\"%s\","
           "\"fusion\":\"hdr\",\"film_engine\":\"%s\",\"lut_applied\":%d,\"film_applied\":%d,"
           "\"source_bits\":%d,"
           "\"white_balance\":{\"r\":%.6f,\"g\":%.6f,\"b\":%.6f,\"applied\":%d},"
           "\"exposure\":{\"seconds\":%.9f,\"fnumber\":%.6f,\"iso\":%d,\"bias_ev\":%.6f},"
           "\"hdr\":{\"tonemap\":\"%s\",\"exposure_ev\":%.6f,\"white\":%.6f,\"deghost\":%d,"
           "\"aperture_assumed\":%d,\"explicit_exposures\":%d,"
           "\"dng_scale\":%.6f,\"dng_baseline_ev\":%.6f,"
           "\"tiles\":%d,\"samples\":%llu,\"saturated\":%llu,\"rejected\":%llu},"
           "\"memory\":{\"budget\":%llu,\"frame_window\":%llu,\"registration\":%llu,"
           "\"hdr_working\":%llu,\"film\":%llu,\"linear_frame\":0,\"row_buffers\":0,\"peak_rss\":%llu},"
           "\"registration\":[",
           is_16 ? 16 : 8,
           is_dng ? "linear" : "srgb",
           is_dng ? "linear camera RGB (sRGB primaries, D65)" : "sRGB IEC61966-2.1",
           (bfilm && bfilm->active) ? (bfilm->is_advanced ? "advanced" : "legacy") : "none",
           (!is_dng && g_have_lut) ? 1 : 0,
           (!is_dng && bfilm && bfilm->active) ? 1 : 0,
           rep.meta.source_bits,
           (double)rep.meta.wb_r_q16 / 65536.0,
           (double)rep.meta.wb_g_q16 / 65536.0,
           (double)rep.meta.wb_b_q16 / 65536.0,
           is_dng ? 0 : 1,
           rep.meta.exposure_seconds, rep.meta.fnumber, rep.meta.iso, rep.meta.exposure_bias_ev,
           bridge_hdr_tonemap_name(job.tonemap), job.tonemap_exposure_ev, job.tonemap_white,
           job.enable_deghost, rep.aperture_assumed, rep.explicit_exposures_used,
           rep.dng_scale, rep.dng_baseline_ev,
           rep.hdr_tiles, rep.hdr_samples, rep.hdr_saturated, rep.hdr_rejected,
           (unsigned long long)job.ram_budget,
           (unsigned long long)rep.mem_frame_window,
           (unsigned long long)rep.mem_registration,
           (unsigned long long)rep.mem_hdr_working,
           (unsigned long long)rep.mem_film,
           (unsigned long long)rep.peak_rss);
    for (i = 0; i < rep.nframes; i++) {
        const hdr_seq_frame_t *f = &rep.frames[i];
        printf("%s{\"source\":%d,\"used\":%d,\"reference\":%d,\"exposure\":%.6f,\"ev\":%.4f,"
               "\"dx\":%.4f,\"dy\":%.4f,\"rotation_deg\":%.5f,\"confidence\":%d,"
               "\"motion\":%d,\"moving_tiles\":%d,\"warp\":%d,\"reason\":",
               i ? "," : "", i, f->used, f->is_reference, f->exposure, f->ev,
               f->tx, f->ty, f->theta * 180.0 / 3.14159265358979323846,
               f->confidence, f->motion_milli, f->moving_tiles, f->warp);
        if (f->reason) bridge_json_string(f->reason); else printf("null");
        printf("}");
    }
    printf("]}\n");
    hdr_seq_report_free(&rep);
    return 0;
}
