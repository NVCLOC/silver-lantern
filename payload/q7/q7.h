/* Q7 route-B ABI between the permanent 8 KiB resident (AUTOEXEC.BIN) and the staged
 * module (A:/SL/ENGINE.BIN) loaded on demand into Canon's application heap.
 *
 * The resident owns boot/coexistence, the CtrlSrv prefilter/controller stack, window
 * lifetime, LCD power, the CF/capture interlock (CfProtectOn + SRec_Cf parked,
 * RESEARCH §4ac), SHA-256 verification, and module allocation/freeing.
 * ENGINE.BIN owns menu command logic, 4bpp row rendering, DCF CR2 discovery, and the
 * full photography engine (14 film stocks, grain, halation/bloom, 2D NR, 2X-4X linear
 * multi-exposure with 4 blend modes, 3-frame Bayer HDR, and streaming JPEG).
 * GPLv2. Part of Silver Lantern. */
#ifndef SL_Q7_H
#define SL_Q7_H
#include <stdint.h>

#define Q7_ABI 0x51370004u
#define Q7_HEADER 16u                   /* "SLQ7", image bytes, memory bytes, fixup count */
#define Q7_STOCKS 14u                   /* STD + all 13 shipped .film stocks */
#define Q7_CANON_RESERVE (512u * 1024u) /* free Canon app-heap floor kept untouched */

/* Module entry operations (dispatched through q7_entry at offset 0 of ENGINE.BIN). */
enum {
    Q7_OP_CMD = 1u,
    Q7_OP_PREP = 2u,
    Q7_OP_PAINT = 3u,
    Q7_OP_DEVELOP = 4u
};

/* Tabs and develop states. */
enum { TAB_FILM = 0, TAB_EXP = 1, TAB_SYS = 2, TAB_DEV = 3, TAB_COUNT = 4 };
enum { DEV_IDLE = 0, DEV_BUSY = 1, DEV_DONE = 2, DEV_ERR = 3 };

/* check() results. */
enum { Q7_GO = 0, Q7_CANCEL = 1, Q7_LOST = 2 };

/* Glue statuses. Engine failures are the negative sl_status_t values. */
enum {
    Q7_DONE = 0,
    Q7_E_LOCK = 0x101,    /* Canon refused or could not prove the card session */
    Q7_E_HEAP = 0x102,    /* Canon heap below the reserve, or no contiguous block */
    Q7_E_LOAD = 0x103,    /* ENGINE.BIN missing, short, long, or not this build's pair */
    Q7_E_ROM = 0x104,     /* a Canon entry point the module calls did not fingerprint */
    Q7_E_INPUT = 0x105,   /* fewer newest CR2s in the newest DCIM folder than frames */
    Q7_E_NAME = 0x106,    /* A:/SL/Snnnn_00..99.JPG all exist */
    Q7_E_CANCEL = 0x107,  /* menu closed, half-shutter, or capture: cleaned up */
    Q7_E_LOST = 0x108,    /* session lost: no further card call was made */
    Q7_E_ARENA = 0x109,   /* job arena request refused by the heap reserve */
    Q7_E_OUTPUT = 0x10A,  /* output create/write/close failed (output removed) */
    Q7_E_ABI = 0x10B
};

/* Persistent UI/develop state kept in resident BSS across module load/unload cycles. */
typedef struct {
    uint32_t sys[14];
    volatile uint32_t request;
    volatile uint32_t last_cmd;
    volatile uint32_t dev_req;
    volatile uint32_t dev_code;
    volatile uint32_t dev_out;
    volatile uint16_t dev_prog;
    volatile uint8_t dev_state;
    volatile uint8_t dev_busy;
    volatile uint8_t menu_dirty;
    volatile uint8_t cur_tab;
    volatile uint8_t cur_row[2];
    volatile uint8_t opts[9];
} q7_ui_state;

typedef struct {
    q7_ui_state *ui;
    uint32_t pending;
    uint32_t cmd;
} q7_cmd_arg;

typedef struct {
    q7_ui_state *ui;
    uintptr_t ctx_fb;
    uint32_t cap_bits;
    uint32_t cmd_count;
    uint32_t tick_count;
    uint32_t draw_count;
} q7_prep_arg;

typedef struct {
    volatile uint8_t *dst;
    uint32_t row;
    uint32_t ink;
    const q7_ui_state *ui;
} q7_paint_arg;

typedef struct q7_services q7_services;

typedef struct {
    uint32_t abi;
    uint8_t options[9];          /* FILM (stock,grain,hilight,contr,keep_cr2) + EXP (hdr,multi,nr,blend) */
    uint8_t reserved[3];
    int (*check)(unsigned progress);
    const q7_services *services; /* NULL on the camera: Canon 1.0.6 ROM entry points */
    uint32_t output;             /* out: BCD 0x00nnnnkk for A:/SL/Snnnn_kk.JPG */
    uint32_t high_water;         /* out: peak job arena bytes used */
} q7_ctx;

/* Canon 1.0.6 calling shapes (docs/CF_READONLY_ACCESS.md, RESEARCH §4ac). */
struct q7_services {
    const char *root;                                    /* "A:" on camera; temp dir in POSIX tests */
    int (*open)(const char *path, int flags, int mode);  /* FIO_OpenFile, flags 0 = O_RDONLY */
    int (*read)(int fd, void *buf, int bytes);           /* FIO_ReadFile */
    int (*seek)(int fd, int offset, int whence);         /* FIO_SeekFile (lseek) */
    int (*close)(int fd);                                /* FIO_CloseFile: 0 or -1 */
    int (*size)(const char *path, uint32_t *bytes);      /* FIO_GetFileSize: 0 or -1 */
    int (*create)(const char *path, int mode);           /* FIO_CreateFile: fd or -1 */
    int (*write)(int fd, const void *buf, int bytes);    /* FIO_WriteFile */
    int (*remove)(const char *path);                     /* FIO_RemoveFile: 0 or -1 */
    void *(*opendir)(const char *path);                  /* VxWorks dirLib */
    const char *(*readdir)(void *dir);                   /* &DIR->dd_dirent; d_name at +0 */
    int (*closedir)(void *dir);
    void *(*alloc)(unsigned bytes);                      /* 0xFFB17F1C, NULL when exhausted */
    void (*free)(void *block);                           /* 0xFFB17F38 */
    void (*dcache_flush)(void);                          /* 0xFFB2FEF4 clean+invalidate whole D-cache */
    uintptr_t uncached;                                  /* 0x10000000 on camera; 0 on POSIX */
    uintptr_t heap;                                      /* 0xDFA8 on camera; 0 on POSIX */
    uint32_t reserve;                                    /* Canon free-heap floor in bytes */
    uint32_t max_arena;                                  /* 0 = mode exact need; >0 overrides cap */
};

int q7_entry(unsigned op, void *arg);
int q7_main(q7_ctx *ctx);
int q7_menu_cmd(q7_cmd_arg *a);
unsigned q7_prep_draw(q7_prep_arg *a);
void q7_paint_row(const q7_paint_arg *a);
#endif
