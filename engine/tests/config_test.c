/* config_test.c — independently runnable config backend tests.
 *
 * Covers: serialization round trips, invalid values, corruption, missing files,
 * interrupted saves, deterministic behavior, allocation ownership, and dual-slot
 * recovery that does not assume FAT rename atomicity.
 *
 * Compile (from engine/):
 *   cc -O2 -std=c99 -Wall -Wextra -Wno-unused-parameter -I./src -o config_test \
 *     tests/config_test.c src/config.c src/config_file.c src/film.c src/color.c -lm
 * Run:
 *   ./config_test
 *
 * GPLv2. Part of Silver Lantern.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

#include "../src/config.h"
#include "../src/film.h"
#include "../src/fixed.h"

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { g_pass++; } \
    else { g_fail++; printf("  FAIL: %s  (%s:%d)\n", msg, __FILE__, __LINE__); } \
} while (0)

static int cfg_eq(const sl_config_t *a, const sl_config_t *b) {
    if (a->version != b->version) return 0;
    if (a->sequence != b->sequence) return 0;
    if (strncmp(a->profile_name, b->profile_name, SL_PROFILE_NAME_MAX) != 0) return 0;
    if (a->profile_index != b->profile_index) return 0;
    if (a->use_custom_recipe != b->use_custom_recipe) return 0;
    if (memcmp(&a->custom_recipe, &b->custom_recipe, sizeof(sl_profile_t)) != 0) return 0;
    if (a->me_mode != b->me_mode) return 0;
    if (a->me_frames != b->me_frames) return 0;
    if (a->blend_intensity != b->blend_intensity) return 0;
    if (a->extended_iso_stops != b->extended_iso_stops) return 0;
    if (a->nr_strength != b->nr_strength) return 0;
    if (a->raw_preserve != b->raw_preserve) return 0;
    if (a->output_quality != b->output_quality) return 0;
    if (a->show_histogram != b->show_histogram) return 0;
    if (a->show_exposure != b->show_exposure) return 0;
    if (a->show_profile != b->show_profile) return 0;
    if (a->downscale_mode != b->downscale_mode) return 0;
    return 1;
}

static void write_bytes(const char *path, const void *buf, size_t len) {
    FILE *f = fopen(path, "wb");
    int ok = f && fwrite(buf, 1, len, f) == len;
    if (f && fclose(f) != 0) ok = 0;
    CHECK(ok, "fixture write");
}

static int read_cfg_file(const char *path, sl_config_t *out, sl_config_report_t *rep) {
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    FILE *f = fopen(path, "rb");
    long sz;
    size_t n;
    if (rep) memset(rep, 0, sizeof *rep);
    sl_config_defaults(out);
    if (!f) return SL_CFG_ERR_NOT_FOUND;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return SL_CFG_ERR_IO; }
    sz = ftell(f);
    if (sz < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return SL_CFG_ERR_IO; }
    if ((size_t)sz > sizeof buf) { fclose(f); return SL_CFG_ERR_TOO_LARGE; }
    n = fread(buf, 1, (size_t)sz, f);
    fclose(f);
    if (n != (size_t)sz) return SL_CFG_ERR_IO;
    return sl_config_parse(out, buf, n, rep);
}

static void make_paths(const char *base, char *s0, size_t s0c, char *s1, size_t s1c, char *bak, size_t bakc, char *tmp, size_t tmpc) {
    snprintf(s0, s0c, "%s.s0", base);
    snprintf(s1, s1c, "%s.s1", base);
    snprintf(bak, bakc, "%s.bak", base);
    snprintf(tmp, tmpc, "%s.tmp", base);
}

static void cleanup_base(const char *base) {
    char p[1024];
    snprintf(p, sizeof p, "%s", base); remove(p);
    snprintf(p, sizeof p, "%s.s0", base); remove(p);
    snprintf(p, sizeof p, "%s.s1", base); remove(p);
    snprintf(p, sizeof p, "%s.bak", base); remove(p);
    snprintf(p, sizeof p, "%s.tmp", base); remove(p);
}

static void test_defaults(void) {
    sl_config_t c;
    printf("defaults\n");
    sl_config_defaults(&c);
    CHECK(c.version == SL_CONFIG_VERSION, "default version");
    CHECK(c.sequence == 0, "default sequence");
    CHECK(c.profile_index == 0, "default profile_index");
    CHECK(c.use_custom_recipe == 0, "default no custom recipe");
    CHECK(c.me_mode == 1 /* SL_BLEND_AVG */, "default me_mode AVG");
    CHECK(c.me_frames == 2, "default me_frames");
    CHECK(c.blend_intensity == FX_ONE, "default blend_intensity");
    CHECK(c.extended_iso_stops == 0, "default iso stops");
    CHECK(c.nr_strength == FX_HALF, "default nr_strength");
    CHECK(c.raw_preserve == 1, "default raw_preserve");
    CHECK(c.output_quality == 2, "default output_quality");
    CHECK(c.show_histogram == 1, "default show_histogram");
    CHECK(c.show_exposure == 1, "default show_exposure");
    CHECK(c.show_profile == 1, "default show_profile");
    CHECK(c.downscale_mode == 2, "default downscale_mode");
}

static void test_round_trip_and_determinism(void) {
    sl_config_t c, d;
    uint8_t buf1[SL_CONFIG_MAX_BYTES], buf2[SL_CONFIG_MAX_BYTES];
    sl_config_report_t rep;
    int n1, n2;
    printf("round-trip/determinism\n");
    sl_config_defaults(&c);
    c.profile_index = 3;
    strcpy(c.profile_name, "portra400");
    c.use_custom_recipe = 1;
    sl_profile_defaults(&c.custom_recipe);
    strcpy(c.custom_recipe.name, "MyRecipe");
    c.custom_recipe.contrast = fx_mul(FX_ONE, 81920);
    c.custom_recipe.is_bw = 1;
    c.custom_recipe.grain_intensity = FX_HALF;
    c.me_mode = 3; /* LIGHTEN */
    c.me_frames = 7;
    c.blend_intensity = fx_from_num_den(1, 2);
    c.extended_iso_stops = 2;
    c.nr_strength = fx_from_num_den(3, 4);
    c.raw_preserve = 0;
    c.output_quality = 1;
    c.show_histogram = 0;
    c.show_exposure = 0;
    c.show_profile = 1;
    c.downscale_mode = 1;
    c.sequence = 42;

    n1 = sl_config_serialize(&c, buf1, sizeof buf1);
    n2 = sl_config_serialize(&c, buf2, sizeof buf2);
    CHECK(n1 > 0, "serialize returns size");
    CHECK(n1 == n2, "serialize deterministic size");
    CHECK(memcmp(buf1, buf2, (size_t)n1) == 0, "serialize deterministic bytes");
    CHECK((size_t)n1 == sl_config_serialized_size(&c), "serialized_size matches");

    memset(&d, 0, sizeof d);
    CHECK(sl_config_parse(&d, buf1, (size_t)n1, &rep) == SL_CFG_OK, "parse ok");
    CHECK(rep.defaults_used == 0, "parse no defaults");
    CHECK(rep.bad_checksum == 0, "parse no checksum error");
    CHECK(cfg_eq(&c, &d), "round-trip equal");
}

static void test_invalid_and_corruption(void) {
    sl_config_t c, d;
    sl_config_report_t rep;
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    int n;
    printf("invalid/corruption\n");
    sl_config_defaults(&c);
    c.me_frames = 5;
    c.sequence = 7;
    n = sl_config_serialize(&c, buf, sizeof buf);
    CHECK(n > 0, "serialize for corruption tests");

    /* bad magic */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        memcpy(b2, buf, (size_t)n);
        b2[0] ^= 1;
        CHECK(sl_config_parse(&d, b2, (size_t)n, &rep) == SL_CFG_ERR_BAD_MAGIC, "bad magic rejected");
        CHECK(rep.defaults_used == 1, "bad magic defaults");
        CHECK(d.me_frames == 2, "bad magic no partial apply");
    }
    /* bad checksum */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        memcpy(b2, buf, (size_t)n);
        b2[SL_CONFIG_HEADER_BYTES + 2] ^= 0xFF;
        CHECK(sl_config_parse(&d, b2, (size_t)n, &rep) == SL_CFG_ERR_CHECKSUM, "bad checksum rejected");
        CHECK(rep.bad_checksum == 1, "bad checksum reported");
        CHECK(rep.defaults_used == 1, "bad checksum defaults");
    }
    /* truncated */
    {
        CHECK(sl_config_parse(&d, buf, (size_t)n - 1, &rep) != SL_CFG_OK, "truncated rejected");
        CHECK(rep.defaults_used == 1, "truncated defaults");
    }
    /* too small */
    CHECK(sl_config_parse(&d, buf, 4, &rep) == SL_CFG_ERR_TOO_SMALL, "too small rejected");
    /* unsupported version */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        uint32_t crc;
        memcpy(b2, buf, (size_t)n);
        b2[4] = 99; b2[5] = 0;
        crc = sl_config_crc32(b2 + SL_CONFIG_HEADER_BYTES, (size_t)n - SL_CONFIG_HEADER_BYTES);
        b2[12] = (uint8_t)(crc & 0xFFu); b2[13] = (uint8_t)((crc >> 8) & 0xFFu);
        b2[14] = (uint8_t)((crc >> 16) & 0xFFu); b2[15] = (uint8_t)((crc >> 24) & 0xFFu);
        CHECK(sl_config_parse(&d, b2, (size_t)n, &rep) == SL_CFG_ERR_UNSUPPORTED, "unsupported version rejected");
        CHECK(rep.unsupported_version == 1, "unsupported reported");
        CHECK(rep.defaults_used == 1, "unsupported defaults");
    }
    /* malformed total_size */
    {
        uint8_t b2[SL_CONFIG_MAX_BYTES];
        memcpy(b2, buf, (size_t)n);
        b2[8] = 1; b2[9] = 0; b2[10] = 0; b2[11] = 0;
        CHECK(sl_config_parse(&d, b2, (size_t)n, &rep) == SL_CFG_ERR_MALFORMED, "bad total_size rejected");
    }
    /* too large */
    CHECK(sl_config_parse(&d, buf, SL_CONFIG_MAX_BYTES + 1u, &rep) == SL_CFG_ERR_TOO_LARGE, "too large rejected");
    /* NULL/invalid args */
    CHECK(sl_config_serialize(NULL, buf, sizeof buf) == SL_CFG_ERR_INVALID_ARG, "serialize NULL c");
    CHECK(sl_config_serialize(&c, NULL, sizeof buf) == SL_CFG_ERR_INVALID_ARG, "serialize NULL buf");
    CHECK(sl_config_serialize(&c, buf, 8) == SL_CFG_ERR_TOO_LARGE, "serialize small buf");
    CHECK(sl_config_parse(NULL, buf, (size_t)n, &rep) == SL_CFG_ERR_INVALID_ARG, "parse NULL c");
    CHECK(sl_config_parse(&c, NULL, (size_t)n, &rep) == SL_CFG_ERR_INVALID_ARG, "parse NULL buf");
}

static void test_forward_compat(void) {
    sl_config_t c, d;
    sl_config_report_t rep;
    uint8_t buf[SL_CONFIG_MAX_BYTES + 32];
    int n;
    uint32_t new_total, crc;
    printf("forward-compat\n");
    sl_config_defaults(&c);
    c.me_frames = 6;
    c.custom_recipe.is_bw = 1;
    n = sl_config_serialize(&c, buf, sizeof buf);
    CHECK(n > 0, "serialize");
    buf[n] = 0xAA; buf[n + 1] = 0xBB; buf[n + 2] = 0xCC; buf[n + 3] = 0xDD;
    new_total = (uint32_t)n + 4u;
    buf[8] = (uint8_t)(new_total & 0xFFu);
    buf[9] = (uint8_t)((new_total >> 8) & 0xFFu);
    buf[10] = (uint8_t)((new_total >> 16) & 0xFFu);
    buf[11] = (uint8_t)((new_total >> 24) & 0xFFu);
    crc = sl_config_crc32(buf + SL_CONFIG_HEADER_BYTES, new_total - SL_CONFIG_HEADER_BYTES);
    buf[12] = (uint8_t)(crc & 0xFFu);
    buf[13] = (uint8_t)((crc >> 8) & 0xFFu);
    buf[14] = (uint8_t)((crc >> 16) & 0xFFu);
    buf[15] = (uint8_t)((crc >> 24) & 0xFFu);
    CHECK(sl_config_parse(&d, buf, new_total, &rep) == SL_CFG_OK, "forward compat parse ok");
    CHECK(rep.unknown_fields == 1, "unknown fields reported");
    CHECK(d.me_frames == 6, "known field preserved");
    CHECK(d.custom_recipe.is_bw == 1, "recipe preserved");
}

static void test_validation_ranges(void) {
    sl_config_t c;
    int clamped;
    printf("validation/ranges\n");
    sl_config_defaults(&c);
    c.me_mode = 99;
    c.me_frames = 999;
    c.extended_iso_stops = -5;
    c.nr_strength = fx_from_int(5);
    c.output_quality = -1;
    c.downscale_mode = 77;
    c.blend_intensity = fx_from_int(-2);
    c.profile_index = -10;
    c.use_custom_recipe = 7;
    c.custom_recipe.wb_r = fx_from_int(99);
    c.custom_recipe.saturation = fx_from_int(-3);
    c.custom_recipe.grain_intensity = fx_from_int(2);
    c.custom_recipe.is_bw = 7;
    c.show_histogram = 5;
    clamped = sl_config_validate(&c);
    CHECK(clamped > 0, "validate reports clamps");
    CHECK(c.me_mode == 4, "clamp me_mode");
    CHECK(c.me_frames == 9, "clamp me_frames");
    CHECK(c.extended_iso_stops == 0, "clamp iso stops");
    CHECK(c.nr_strength == FX_ONE, "clamp nr_strength");
    CHECK(c.output_quality == 0, "clamp output_quality");
    CHECK(c.downscale_mode == 2, "clamp downscale");
    CHECK(c.blend_intensity == 0, "clamp blend_intensity");
    CHECK(c.profile_index == 0, "clamp profile_index");
    CHECK(c.use_custom_recipe == 1, "clamp use_custom_recipe");
    CHECK(c.custom_recipe.wb_r == fx_from_int(4), "clamp recipe wb_r");
    CHECK(c.custom_recipe.saturation == 0, "clamp recipe saturation");
    CHECK(c.custom_recipe.grain_intensity == FX_ONE, "clamp recipe grain");
    CHECK(c.custom_recipe.is_bw == 1, "clamp recipe is_bw");
    CHECK(c.show_histogram == 1, "clamp bool");
}

static void test_profile_selection_and_recipe(void) {
    sl_profile_t profiles[3];
    sl_config_t c;
    const sl_profile_t *r;
    int idx;
    printf("profile-selection/recipe\n");
    sl_profile_defaults(&profiles[0]); strcpy(profiles[0].name, "P0");
    sl_profile_defaults(&profiles[1]); strcpy(profiles[1].name, "P1");
    sl_profile_defaults(&profiles[2]); strcpy(profiles[2].name, "P2");
    sl_config_defaults(&c);

    sl_config_select_profile(&c, 1, profiles, 3);
    CHECK(c.profile_index == 1, "select index");
    CHECK(strcmp(c.profile_name, "P1") == 0, "select name");
    CHECK(c.use_custom_recipe == 0, "select clears custom");
    r = sl_config_resolve_profile(&c, profiles, 3, &idx);
    CHECK(r == &profiles[1] && idx == 1, "resolve by index");

    strcpy(c.profile_name, "P2"); c.profile_index = 99;
    r = sl_config_resolve_profile(&c, profiles, 3, &idx);
    CHECK(r == &profiles[2] && idx == 2, "resolve by name fallback");

    sl_config_set_custom_recipe(&c, &profiles[0]);
    CHECK(c.use_custom_recipe == 1, "custom active");
    r = sl_config_resolve_profile(&c, profiles, 3, &idx);
    CHECK(r == &c.custom_recipe && idx == -1, "resolve custom");

    /* NULL/edge cases */
    CHECK(sl_config_resolve_profile(NULL, profiles, 3, &idx) == NULL, "resolve NULL config");
    sl_config_defaults(&c);
    r = sl_config_resolve_profile(&c, NULL, 0, &idx);
    CHECK(r == NULL, "resolve no profiles");
}

static void test_file_round_trip(void) {
    const char *base = "/tmp/sl_cfg_rt";
    char s0[1024], s1[1024], bak[1024], tmp[1024];
    sl_config_t c, d;
    sl_config_report_t rep;
    int rc;
    printf("file-round-trip\n");
    cleanup_base(base);
    make_paths(base, s0, sizeof s0, s1, sizeof s1, bak, sizeof bak, tmp, sizeof tmp);

    sl_config_defaults(&c);
    c.profile_index = 4; c.me_frames = 3; strcpy(c.profile_name, "Velvia");
    c.use_custom_recipe = 1; strcpy(c.custom_recipe.name, "Custom");
    c.custom_recipe.contrast = fx_from_num_den(5, 4);
    rc = sl_config_save_file(&c, base, bak);
    CHECK(rc == SL_CFG_OK, "save ok");

    memset(&d, 0, sizeof d);
    rc = sl_config_load_file(&d, base, bak, &rep);
    CHECK(rc == SL_CFG_OK, "load ok");
    CHECK(d.profile_index == 4, "loaded profile_index");
    CHECK(d.me_frames == 3, "loaded me_frames");
    CHECK(strcmp(d.profile_name, "Velvia") == 0, "loaded profile_name");
    CHECK(d.use_custom_recipe == 1, "loaded custom flag");
    CHECK(strcmp(d.custom_recipe.name, "Custom") == 0, "loaded recipe name");
    CHECK(d.sequence >= 1, "sequence assigned");

    /* legacy backup should also be valid */
    memset(&d, 0, sizeof d);
    rc = sl_config_load_file(&d, bak, NULL, &rep);
    CHECK(rc == SL_CFG_OK, "backup load ok");

    cleanup_base(base);
}

static void test_missing_file(void) {
    const char *base = "/tmp/sl_cfg_missing";
    sl_config_t c;
    sl_config_report_t rep;
    int rc;
    printf("missing-file\n");
    cleanup_base(base);
    sl_config_defaults(&c); c.me_frames = 9;
    rc = sl_config_load_file(&c, base, NULL, &rep);
    CHECK(rc == SL_CFG_ERR_NOT_FOUND, "missing returns not found");
    CHECK(c.me_frames == 2, "missing gives defaults");
    CHECK(rep.defaults_used == 1, "missing report defaults");
    cleanup_base(base);
}

static void test_corrupt_and_backup_recovery(void) {
    const char *base = "/tmp/sl_cfg_corrupt";
    char s0[1024], s1[1024], bak[1024], tmp[1024];
    sl_config_t c, d;
    sl_config_report_t rep;
    FILE *f;
    printf("corrupt/backup-recovery\n");
    cleanup_base(base);
    make_paths(base, s0, sizeof s0, s1, sizeof s1, bak, sizeof bak, tmp, sizeof tmp);
    sl_config_defaults(&c); c.me_frames = 6; c.profile_index = 2;
    CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save for corrupt test");

    /* corrupt primary legacy file and slots - leave bak valid */
    f = fopen(base, "wb"); if (f) { fwrite("garbage", 1, 7, f); fclose(f); }
    f = fopen(s0, "wb"); if (f) { fwrite("bad", 1, 3, f); fclose(f); }
    f = fopen(s1, "wb"); if (f) { fwrite("bad", 1, 3, f); fclose(f); }
    /* bak was written by save_file as valid; keep it */
    memset(&d, 0, sizeof d);
    CHECK(sl_config_load_file(&d, base, bak, &rep) == SL_CFG_OK, "fallback to backup ok");
    CHECK(d.me_frames == 6, "backup content preserved");

    cleanup_base(base);
}

static void test_both_corrupt(void) {
    const char *base = "/tmp/sl_cfg_bothbad";
    char s0[1024], s1[1024], bak[1024], tmp[1024];
    sl_config_t d;
    sl_config_report_t rep;
    int rc;
    printf("both-corrupt\n");
    cleanup_base(base);
    make_paths(base, s0, sizeof s0, s1, sizeof s1, bak, sizeof bak, tmp, sizeof tmp);
    write_bytes(base, "garbage", 7);
    write_bytes(bak, "also bad", 8);
    write_bytes(s0, "slot0bad", 8);
    write_bytes(s1, "slot1bad", 8);
    memset(&d, 0, sizeof d); d.me_frames = 9;
    rc = sl_config_load_file(&d, base, bak, &rep);
    CHECK(rc != SL_CFG_OK, "both bad returns error");
    CHECK(d.me_frames == 2, "both bad defaults");
    CHECK(rep.defaults_used == 1, "both bad report defaults");
    cleanup_base(base);
}

static void test_interrupted_save_dual_slot(void) {
    const char *base = "/tmp/sl_cfg_interrupt";
    char s0[1024], s1[1024], bak[1024], tmp[1024];
    sl_config_t c, d;
    sl_config_report_t rep;
    int rc;
    printf("interrupted-save/dual-slot\n");
    cleanup_base(base);
    make_paths(base, s0, sizeof s0, s1, sizeof s1, bak, sizeof bak, tmp, sizeof tmp);

    sl_config_defaults(&c); c.me_frames = 4; strcpy(c.profile_name, "First");
    CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save v1");
    CHECK(sl_config_load_file(&d, base, bak, &rep) == SL_CFG_OK, "load v1");
    CHECK(d.me_frames == 4, "v1 content");

    /* simulate interrupted save: corrupt the newest slot and leave temp behind */
    {
        sl_config_t v2, r0c, r1c;
        sl_config_report_t r0r, r1r;
        int r0ok, r1ok;
        sl_config_defaults(&v2); v2.me_frames = 8; strcpy(v2.profile_name, "Second");
        CHECK(sl_config_save_file(&v2, base, bak) == SL_CFG_OK, "save v2");

        r0ok = (read_cfg_file(s0, &r0c, &r0r) == SL_CFG_OK);
        r1ok = (read_cfg_file(s1, &r1c, &r1r) == SL_CFG_OK);
        if (r0ok && (!r1ok || r0c.sequence >= r1c.sequence))
            write_bytes(s0, "partial", 7);
        else
            write_bytes(s1, "partial", 7);
        write_bytes(tmp, "tmpjunk", 7);

        memset(&d, 0, sizeof d);
        rc = sl_config_load_file(&d, base, bak, &rep);
        CHECK(rc == SL_CFG_OK, "load after interrupted slot corruption");
        CHECK(d.me_frames == 4 || d.me_frames == 8, "recovered valid config");
        CHECK(rep.defaults_used == 0, "recovered without defaults");
    }
    cleanup_base(base);
}

static void test_dual_slot_sequence(void) {
    const char *base = "/tmp/sl_cfg_seq";
    char s0[1024], s1[1024], bak[1024], tmp[1024];
    sl_config_t c, d;
    sl_config_report_t rep;
    printf("dual-slot-sequence\n");
    cleanup_base(base);
    make_paths(base, s0, sizeof s0, s1, sizeof s1, bak, sizeof bak, tmp, sizeof tmp);

    sl_config_defaults(&c); c.me_frames = 1;
    CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save seq 1");
    sl_config_defaults(&c); c.me_frames = 2;
    CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save seq 2");
    sl_config_defaults(&c); c.me_frames = 3;
    CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save seq 3");

    CHECK(sl_config_load_file(&d, base, bak, &rep) == SL_CFG_OK, "load latest");
    CHECK(d.me_frames == 3, "latest sequence wins");
    CHECK(d.sequence >= 3, "sequence monotonic");

    /* corrupt newest slot, older valid slot should be loaded */
    {
        sl_config_t r0c, r1c;
        sl_config_report_t r0r, r1r;
        int r0ok = (read_cfg_file(s0, &r0c, &r0r) == SL_CFG_OK);
        int r1ok = (read_cfg_file(s1, &r1c, &r1r) == SL_CFG_OK);
        if (r0ok && (!r1ok || r0c.sequence >= r1c.sequence))
            write_bytes(s0, "broken", 6);
        else
            write_bytes(s1, "broken", 6);
    }
    memset(&d, 0, sizeof d);
    CHECK(sl_config_load_file(&d, base, bak, &rep) == SL_CFG_OK, "load after newest corrupt");
    CHECK(d.me_frames == 1 || d.me_frames == 2 || d.me_frames == 3, "recovered from valid slot");
    CHECK(rep.defaults_used == 0, "no defaults on slot recovery");

    /* sequence wrap: slot 0 holds 0xFFFFFFFF, the next save wraps to 0 in slot 1 and must win */
    cleanup_base(base);
    {
        uint8_t buf[SL_CONFIG_MAX_BYTES];
        int n;
        sl_config_defaults(&c); c.me_frames = 1; c.sequence = 0xFFFFFFFFu;
        n = sl_config_serialize(&c, buf, sizeof buf);
        CHECK(n > 0, "serialize wrap slot");
        if (n > 0) write_bytes(s0, buf, (size_t)n);
        sl_config_defaults(&c); c.me_frames = 2;
        CHECK(sl_config_save_file(&c, base, bak) == SL_CFG_OK, "save across sequence wrap");
        memset(&d, 0, sizeof d);
        CHECK(sl_config_load_file(&d, base, bak, &rep) == SL_CFG_OK, "load after wrap");
        CHECK(d.me_frames == 2 && d.sequence == 0u, "wrapped sequence is newest");
    }

    cleanup_base(base);
}

static void test_caller_owned_buffers(void) {
    sl_config_t c, d;
    uint8_t buf[SL_CONFIG_MAX_BYTES];
    sl_config_report_t rep;
    int n;
    printf("caller-owned-buffers\n");
    /* APIs use caller-provided buffers/structs; no heap ownership transfer. */
    sl_config_defaults(&c);
    c.profile_index = 2;
    n = sl_config_serialize(&c, buf, sizeof buf);
    CHECK(n > 0, "serialize into caller buffer");
    memset(&d, 0, sizeof d);
    CHECK(sl_config_parse(&d, buf, (size_t)n, &rep) == SL_CFG_OK, "parse into caller struct");
    CHECK(d.profile_index == 2, "parsed value correct");
    /* saving/loading use stack/internal buffers only; caller keeps ownership of c/d */
    c.me_frames = 7;
    CHECK(d.me_frames != 7, "caller structs independent");
}

int main(void) {
    printf("config_test (independent)\n");
    test_defaults();
    test_round_trip_and_determinism();
    test_invalid_and_corruption();
    test_forward_compat();
    test_validation_ranges();
    test_profile_selection_and_recipe();
    test_file_round_trip();
    test_missing_file();
    test_corrupt_and_backup_recovery();
    test_both_corrupt();
    test_interrupted_save_dual_slot();
    test_dual_slot_sequence();
    test_caller_owned_buffers();
    printf("== %d passed, %d failed ==\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
