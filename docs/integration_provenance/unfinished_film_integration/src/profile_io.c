/* profile_io.c — see profile_io.h. GPLv2. Part of Silver Lantern. */
#include "profile_io.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* parse a decimal string to Q16 without libc float, e.g. "1.25" -> 81920 */
static fx_t parse_fx(const char *s) {
    int neg = 0; long ip = 0; long frac = 0; long fsc = 1;
    while (*s == ' ' || *s == '\t') s++;
    if (*s == '-') { neg = 1; s++; } else if (*s == '+') s++;
    while (*s >= '0' && *s <= '9') { ip = ip * 10 + (*s - '0'); s++; }
    if (*s == '.') {
        s++;
        while (*s >= '0' && *s <= '9') { frac = frac * 10 + (*s - '0'); fsc *= 10; s++; }
    }
    {
        fx_t v = (fx_t)(ip << FX_SHIFT);
        if (fsc > 1) v += (fx_t)(((int64_t)frac << FX_SHIFT) / fsc);
        return neg ? -v : v;
    }
}

static int streq_tok(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == 0 && *b == 0;
}

int sl_profile_parse(sl_profile_t *p, const char *text) {
    char line[256]; const char *q = text; int li;
    sl_profile_defaults(p);
    while (*q) {
        char key[64]; const char *val; int ki = 0;
        li = 0;
        while (*q && *q != '\n' && li < (int)sizeof(line) - 1) line[li++] = *q++;
        line[li] = 0; if (*q) q++;
        { char *h = strchr(line, '#'); if (h) *h = 0; }
        { int j = 0; while (line[j] == ' ' || line[j] == '\t') j++;
          while (line[j] && line[j] != ' ' && line[j] != '\t' && ki < 63) key[ki++] = line[j++];
          key[ki] = 0; while (line[j] == ' ' || line[j] == '\t') j++; val = line + j; }
        if (key[0] == 0) continue;

        if      (streq_tok(key, "name"))      { strncpy(p->name, val, SL_PROFILE_NAME_MAX-1);
                                                { char *nl = strpbrk(p->name, "\r\n"); if (nl) *nl = 0; } }
        else if (streq_tok(key, "wb_r"))      p->wb_r = parse_fx(val);
        else if (streq_tok(key, "wb_g"))      p->wb_g = parse_fx(val);
        else if (streq_tok(key, "wb_b"))      p->wb_b = parse_fx(val);
        else if (streq_tok(key, "contrast"))  p->contrast = parse_fx(val);
        else if (streq_tok(key, "shadow_lift")) p->shadow_lift = parse_fx(val);
        else if (streq_tok(key, "highlight_soft")) p->highlight_soft = parse_fx(val);
        else if (streq_tok(key, "push_pull")) p->push_pull = parse_fx(val);
        else if (streq_tok(key, "saturation")) p->saturation = parse_fx(val);
        else if (streq_tok(key, "hue_shift")) p->hue_shift = parse_fx(val);
        else if (streq_tok(key, "grain_intensity")) p->grain_intensity = parse_fx(val);
        else if (streq_tok(key, "grain_size")) p->grain_size = parse_fx(val);
        else if (streq_tok(key, "halation_intensity")) p->halation_intensity = parse_fx(val);
        else if (streq_tok(key, "halation_radius")) p->halation_radius = parse_fx(val);
        else if (streq_tok(key, "bloom"))     p->bloom = parse_fx(val);
        else if (streq_tok(key, "chroma_nr")) p->chroma_nr = parse_fx(val);
        else if (streq_tok(key, "luma_nr"))   p->luma_nr = parse_fx(val);
        else if (streq_tok(key, "is_bw"))     p->is_bw = (int)fx_to_int(parse_fx(val));
        else if (streq_tok(key, "black_level")) p->black_level = (uint16_t)fx_to_int(parse_fx(val));
        else if (streq_tok(key, "ccm")) {
            int m; const char *v = val;
            for (m = 0; m < 9; m++) { p->ccm.m[m] = parse_fx(v);
                while (*v && *v != ' ' && *v != '\t') v++;
                while (*v == ' ' || *v == '\t') v++; }
        }
    }
    return 0;
}

int sl_profile_load_file(sl_profile_t *p, const char *path) {
    FILE *f = fopen(path, "rb"); long sz; char *buf; int rc;
    if (!f) return -1;
    fseek(f, 0, SEEK_END); sz = ftell(f); fseek(f, 0, SEEK_SET);
    if (sz < 0 || sz > (1 << 20)) { fclose(f); return -1; }
    buf = (char *)malloc((size_t)sz + 1);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)sz, f) != (size_t)sz) { free(buf); fclose(f); return -1; }
    buf[sz] = 0; fclose(f);
    rc = sl_profile_parse(p, buf);
    free(buf);
    return rc;
}
