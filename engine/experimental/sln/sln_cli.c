/* sln_cli.c — host pack / unpack / validate tool for the .SLN container.
 * GPLv2. Part of Silver Lantern. Host-only: [HOST].
 */
#define _POSIX_C_SOURCE 200809L
#include "sln_format.h"
#include "sha256.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>

static const char *status_name(int st) {
    switch (st) {
    case SLN_OK:         return "complete";
    case SLN_INCOMPLETE: return "incomplete";
    case SLN_INVALID:    return "invalid";
    case SLN_IO:         return "io-error";
    case SLN_RANGE:      return "out-of-range";
    default:             return "unknown";
    }
}

static void hex32(const uint8_t sha[32], char out[65]) {
    static const char digits[] = "0123456789abcdef";
    int i;
    for (i = 0; i < 32; i++) {
        out[i * 2] = digits[sha[i] >> 4];
        out[i * 2 + 1] = digits[sha[i] & 15];
    }
    out[64] = 0;
}

static void print_entry(const sln_entry_t *e, const char *prefix) {
    char hex[65];
    hex32(e->sha_data, hex);
    printf("%s[%u] record=%llu meta=%u data=%llu sha256=%s\n",
           prefix, e->index,
           (unsigned long long)e->record_offset, e->meta_len,
           (unsigned long long)e->data_len, hex);
}

static int usage(void) {
    fprintf(stderr,
        "usage:\n"
        "  sln pack <out.sln> <cr2> <cr2> [cr2 ...]   pack 2-64 CR2 files\n"
        "  sln list <in.sln>                          show exposures and checksums\n"
        "  sln validate <in.sln>                      full structural/checksum check\n"
        "  sln extract <in.sln> <index> <out.cr2> [--meta <out.txt>]\n"
        "  sln unpack <in.sln> <outdir>               extract every exposure\n"
        "  sln recover <in.sln> <out.sln>             rebuild from intact prefix\n");
    return 2;
}

static int cmd_pack(int argc, char **argv) {
    sln_writer_t w;
    int i, rc;

    if (argc < 5) return usage();
    if ((unsigned)(argc - 3) < SLN_MIN_EXPOSURES || (unsigned)(argc - 3) > SLN_MAX_EXPOSURES) {
        fprintf(stderr, "sln: need %d-%d exposures, got %d\n",
                SLN_MIN_EXPOSURES, SLN_MAX_EXPOSURES, argc - 3);
        return 2;
    }
    rc = sln_write_begin(&w, argv[2]);
    if (rc != SLN_OK) {
        fprintf(stderr, "sln: cannot create %s\n", argv[2]);
        return 1;
    }
    for (i = 3; i < argc; i++) {
        rc = sln_write_add(&w, argv[i]);
        if (rc != SLN_OK) {
            fprintf(stderr, "sln: cannot add %s: %s\n", argv[i], status_name(rc));
            sln_write_abort(&w);
            return 1;
        }
        printf("added  %s  (%u/%d)\n", argv[i], w.count, SLN_MAX_EXPOSURES);
    }
    rc = sln_write_finalize(&w);
    if (rc != SLN_OK) {
        fprintf(stderr, "sln: cannot finalize %s: %s\n", argv[2], status_name(rc));
        return 1;
    }
    printf("wrote  %s  exposures=%u\n", argv[2], (unsigned)w.count);
    return 0;
}

static int cmd_validate(int argc, char **argv) {
    sln_index_t idx;
    int st;
    uint32_t i;

    if (argc != 3) return usage();
    st = sln_validate(argv[2], &idx);
    printf("archive: %s\nstate: %s\n", argv[2], status_name(st));
    if (st == SLN_IO) return 2;
    if (st == SLN_INVALID) {
        printf("RESULT: FAIL\n");
        return 2;
    }
    printf("exposures: %u\n", st == SLN_OK ? idx.count : idx.recoverable);
    if (st == SLN_INCOMPLETE)
        printf("corrupt-records-skipped: %u\n", idx.corrupt);
    for (i = 0; i < idx.count; i++) print_entry(&idx.entries[i], "  ");
    if (st == SLN_OK) {
        printf("RESULT: PASS\n");
        return 0;
    }
    printf("RESULT: INCOMPLETE (recover with: sln recover %s <out.sln>)\n", argv[2]);
    return 1;
}

static int cmd_list(int argc, char **argv) {
    sln_index_t idx;
    int st;
    uint32_t i;

    if (argc != 3) return usage();
    st = sln_validate(argv[2], &idx);
    if (st == SLN_IO || st == SLN_INVALID) {
        fprintf(stderr, "sln: %s: %s\n", argv[2], status_name(st));
        return 1;
    }
    printf("%s: %s, %u exposure(s)\n", argv[2], status_name(st),
           st == SLN_OK ? idx.count : idx.recoverable);
    for (i = 0; i < idx.count; i++) print_entry(&idx.entries[i], "");
    return 0;
}

static int parse_index(const char *s, uint32_t *out) {
    char *end = NULL;
    unsigned long v;
    if (!s || !*s) return -1;
    errno = 0;
    v = strtoul(s, &end, 10);
    if (errno || !end || *end || v > 0xFFFFFFFFul) return -1;
    *out = (uint32_t)v;
    return 0;
}

static int cmd_extract(int argc, char **argv) {
    uint32_t index;
    const char *meta = NULL;
    int i, rc;

    if (argc < 5) return usage();
    if (parse_index(argv[3], &index) != 0) {
        fprintf(stderr, "sln: bad exposure index '%s'\n", argv[3]);
        return 2;
    }
    for (i = 5; i < argc; i++) {
        if (strcmp(argv[i], "--meta") == 0 && i + 1 < argc) {
            meta = argv[++i];
        } else {
            return usage();
        }
    }
    rc = sln_extract(argv[2], index, argv[4], meta);
    if (rc != SLN_OK) {
        fprintf(stderr, "sln: extract failed: %s\n", status_name(rc));
        return 1;
    }
    printf("extracted exposure %u -> %s\n", index, argv[4]);
    if (meta) printf("metadata -> %s\n", meta);
    return 0;
}

/* Defense in depth: a stored name must be a single safe path component. */
static int safe_name(const char *name) {
    size_t n;
    if (!name || !*name) return 0;
    if (name[0] == '.') return 0;
    n = strlen(name);
    if (n >= 200) return 0;
    for (; *name; name++) {
        unsigned char c = (unsigned char)*name;
        if (c < 0x20 || c > 0x7e) return 0;
        if (c == '/' || c == '\\' || c == ':') return 0;
    }
    return 1;
}

static int path_exists(const char *path) {
    struct stat st;
    return stat(path, &st) == 0;
}

/* First "key=value" line in the metadata text, NUL-terminated. */
static int meta_get(const char *meta, const char *key, char *out, size_t cap) {
    size_t klen = strlen(key);
    const char *p = meta;
    while (p && *p) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t)(nl - p) : strlen(p);
        if (len > klen && memcmp(p, key, klen) == 0 && p[klen] == '=') {
            size_t vlen = len - klen - 1;
            if (vlen >= cap) vlen = cap - 1;
            memcpy(out, p + klen + 1, vlen);
            out[vlen] = 0;
            return 0;
        }
        p = nl ? nl + 1 : NULL;
    }
    return -1;
}

static int cmd_unpack(int argc, char **argv) {
    sln_index_t idx;
    char *meta = NULL;
    uint32_t i;
    int st, rc = 0;

    if (argc != 4) return usage();
    st = sln_validate(argv[2], &idx);
    if (st != SLN_OK) {
        fprintf(stderr, "sln: %s is %s; run 'sln recover' first\n",
                argv[2], status_name(st));
        return 1;
    }
    if (mkdir(argv[3], 0777) != 0 && errno != EEXIST) {
        fprintf(stderr, "sln: cannot create %s\n", argv[3]);
        return 1;
    }
    meta = (char *)malloc(SLN_MAX_META_BYTES);
    if (!meta) return 1;

    for (i = 0; i < idx.count; i++) {
        char name[256], out[1024], side[1200];
        if (sln_read_metadata(argv[2], i, meta, SLN_MAX_META_BYTES) != SLN_OK) {
            fprintf(stderr, "sln: cannot read metadata for exposure %u\n", i);
            rc = 1;
            break;
        }
        {
            char stored[256];
            if (meta_get(meta, "original_name", stored, sizeof stored) == 0 &&
                safe_name(stored))
                snprintf(name, sizeof name, "%s", stored);
            else
                snprintf(name, sizeof name, "exposure_%04u.CR2", i);
        }
        if (snprintf(out, sizeof out, "%s/%s", argv[3], name) >= (int)sizeof out) {
            fprintf(stderr, "sln: output path too long\n");
            rc = 1;
            break;
        }
        if (path_exists(out) &&
            snprintf(out, sizeof out, "%s/%04u_%s", argv[3], i, name) >= (int)sizeof out) {
            fprintf(stderr, "sln: output path too long\n");
            rc = 1;
            break;
        }
        if (snprintf(side, sizeof side, "%s.meta.txt", out) >= (int)sizeof side) {
            fprintf(stderr, "sln: sidecar path too long\n");
            rc = 1;
            break;
        }
        if (sln_extract(argv[2], i, out, side) != SLN_OK) {
            fprintf(stderr, "sln: cannot extract exposure %u\n", i);
            rc = 1;
            break;
        }
        printf("%s\n", out);
    }
    free(meta);
    return rc;
}

static int cmd_recover(int argc, char **argv) {
    int rc;
    if (argc != 4) return usage();
    rc = sln_recover(argv[2], argv[3]);
    if (rc != SLN_OK) {
        fprintf(stderr, "sln: recover failed: %s\n", status_name(rc));
        return 1;
    }
    printf("recovered %s -> %s\n", argv[2], argv[3]);
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) return usage();
    if (strcmp(argv[1], "pack") == 0) return cmd_pack(argc, argv);
    if (strcmp(argv[1], "list") == 0) return cmd_list(argc, argv);
    if (strcmp(argv[1], "validate") == 0) return cmd_validate(argc, argv);
    if (strcmp(argv[1], "extract") == 0) return cmd_extract(argc, argv);
    if (strcmp(argv[1], "unpack") == 0) return cmd_unpack(argc, argv);
    if (strcmp(argv[1], "recover") == 0) return cmd_recover(argc, argv);
    return usage();
}
