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
#include <stddef.h>

#define Q7_ABI 0x51370005u
#define Q7_HEADER 16u                   /* "SLQ7", image bytes, memory bytes, fixup count */
#define Q7_STOCKS 14u                   /* STD + all 13 shipped .film stocks */
#define Q8_STOCK_CUBE Q7_STOCKS         /* A:/SL/LOOK.SL3, when present in Develop Lab */
#define Q7_CANON_RESERVE (512u * 1024u) /* free Canon app-heap floor kept untouched */

/* Q7b preview: 8-bit luma thumbnail of the developed rows, written as A:/SL/Snnnn_kk.THM.
 * 288 x 170 samples fill the panel at the LCD's 0.444 buffer-pixel aspect (3:2 image). */
#define Q7_THUMB_W 288u
#define Q7_THUMB_H 170u
#define Q7_THUMB_MAGIC 0x31544C53u     /* "SLT1" little-endian */

/* Module entry operations (dispatched through q7_entry at offset 0 of ENGINE.BIN). */
enum {
    Q7_OP_CMD = 1u,
    Q7_OP_PREP = 2u,
    Q7_OP_PAINT = 3u,
    Q7_OP_DEVELOP = 4u,
    Q7_OP_THEME_OFF = 5u,
    /* The resident's window is the whole 720x240 overlay: q7_paint_arg.row is a screen row
     * (Q7_SCREEN_ROWS is the palette commit) and .dst the start of that row. The module paints
     * the 592x192 panel at (64, 24) and opaque margins, so no Canon pixel shows through. */
    Q7_OP_SCREEN = 6u,
    Q8_OP_LV_FILM = 7u      /* q8_lv_arg: film preview on one Live View frame (lvfilm.c) */
};
#define Q7_SCREEN_ROWS 240u

/* Home tiles (q7_ui_state.cur_tab; Live View is the footer entry) and develop states. */
enum {
    T_EMULSION = 0, T_FUSION = 1, T_EXPOSURE = 2, T_LOW_LIGHT = 3, T_DEVELOP = 4, T_SYSTEM = 5,
    T_LIVE_VIEW = 6, T_COUNT = 7
};
enum { DEV_IDLE = 0, DEV_BUSY = 1, DEV_DONE = 2, DEV_ERR = 3 };

/* check() results. A cancel carries the failed resident conditions in bits 4..7 (Q7b
 * diagnostic), so any value other than GO and LOST is a cancel. */
enum { Q7_GO = 0, Q7_CANCEL = 1, Q7_LOST = 2 };
enum {
    Q7_WHY_REQUEST = 0x10u,  /* S.ui.request moved: a CtrlSrv command reached the observer */
    Q7_WHY_PANEL = 0x20u,    /* panel_active() false: window gone, dismissed or draw blocked */
    Q7_WHY_STOCK = 0x40u,    /* stock_allows_panel() false: Canon GUI/LCD/shutter state */
    Q7_WHY_CAPTURE = 0x80u   /* capture_idle() false: CaptureEventFlag not idle */
};

/* DEV tab actions (q7_ui_state.dev_act). */
enum { Q7_ACT_DEVELOP = 0, Q7_ACT_VIEW = 1, Q8_ACT_LAB = 2 };

/* Q7b diagnostic record in q7_ui_state.sys[] (resident BSS, survives module reloads).
 * Written by ENGINE.BIN at the first non-GO check of a job and finalised when the job
 * ends; shown on the DEV and SYS tabs and saved to A:/SL/Q7DIAGkk.TXT by the next job. */
enum {
    Q7D_HEAD = 0,     /* Q7_WHY_* << 24 (bits 28..31) | Q7D_* flags (16..27) | low 16: job status */
    Q7D_T_EVENT,      /* ms from job start to the first non-GO check (0: none) */
    Q7D_ROWS,         /* row at the first non-GO check << 16 | last row reached */
    Q7D_T_TOTAL,      /* ms from job start to job end */
    Q7D_T_PREPASS,    /* ms from job start to the first developed row */
    Q7D_REQUEST,      /* S.ui.request at the event */
    Q7D_DEV_REQ,      /* S.ui.dev_req at the event */
    Q7D_LAST_CMD,     /* last CtrlSrv command the observer saw at the event */
    Q7D_COUNTS,       /* CtrlSrv commands << 16 | panel draws, both during the job */
    Q7D_GUI,          /* [0x1BEC] << 24 | [0x5C2C] << 16 | [0x286C0] << 8 | [0x1E90] (low bytes) */
    Q7D_CAPTURE,      /* CaptureEventFlag bits at the event */
    Q7D_MAIN_STATE,   /* [0x27160] at the event */
    Q7D_HEAD_WIN,     /* GUI window head [0x5C48] at the event */
    Q7D_OWN_WIN,      /* S.window at the event */
    Q7D_WORDS
};
/* Q7D_HEAD bits 16..27 (bits 28..31 hold the resident's Q7_WHY_* >> 4). */
enum {
    Q7D_LCD_ON = 1u << 16,        /* [0x8D68] == 1 */
    Q7D_LCD_DISABLED = 1u << 17,  /* [0x8E78] != 0 */
    Q7D_GUI_SUSPENDED = 1u << 18, /* [0x5C74] != 0 */
    Q7D_BLIT_SUSPENDED = 1u << 19,/* [0x5C6C] != 0 */
    Q7D_CMD_HOLD = 1u << 20,      /* byte [0x597C] != 0 */
    Q7D_POWER_OFF = 1u << 21,     /* [0x27160] & 0x4040 or [0x2CA20] */
    Q7D_NO_INK = 1u << 22,        /* live palette has no two visible neutral inks */
    Q7D_LOST = 1u << 23,          /* the first non-GO check was LOST */
    Q7D_NO_WINDOW = 1u << 24,     /* S.window == 0 */
    Q7D_EVEN_REQ = 1u << 25,      /* dev_req is even (closed) */
    Q7D_DISMISSED = 1u << 26,     /* dev_req == S.dismissed */
    Q7D_BLOCKED = 1u << 27        /* dev_req == S.blocked_draw */
};
/* ui->diag_flags */
enum {
    Q7D_UNSAVED = 1u, Q8_OPTS_SET = 0x80u,
    Q8_SIZE_AUTO = 0u, Q8_SIZE_FAST = 0x10u, Q8_SIZE_FULL = 0x20u, Q8_SIZE_MASK = 0x30u
};

/* Read-only view of the resident state that precedes q7_ui_state in S (runtime/sl_r78_30d.c
 * asserts this layout at compile time). Used only to record diagnostics. */
typedef struct {
    uintptr_t window;
    uint32_t window_request, blocked_draw, dismissed, cmd_count, tick_count, draw_count;
} q7_resident_head;
#define Q7_UI_OFFSET 0x44u

/* Glue statuses. Engine failures are the negative sl_status_t values. */
enum {
    Q7_DONE = 0,
    Q7_E_LOCK = 0x101,    /* Canon refused or could not prove the card session */
    Q7_E_HEAP = 0x102,    /* reserved: heap shortfalls currently report Q7_E_LOCK */
    Q7_E_LOAD = 0x103,    /* reserved: engine load failures currently report Q7_E_LOCK */
    Q7_E_ROM = 0x104,     /* a Canon entry point the module calls did not fingerprint */
    Q7_E_INPUT = 0x105,   /* fewer newest CR2s in the newest DCIM folder than frames */
    Q7_E_NAME = 0x106,    /* A:/SL/Snnnn_00..99.JPG all exist */
    Q7_E_CANCEL = 0x107,  /* menu closed, half-shutter, or capture: cleaned up */
    Q7_E_LOST = 0x108,    /* session lost: no further card call was made */
    Q7_E_ARENA = 0x109,   /* job arena request refused by the heap reserve */
    Q7_E_OUTPUT = 0x10A,  /* output create/write/close failed (output removed) */
    Q7_E_ABI = 0x10B,
    Q7_E_VIEW = 0x10C,    /* VIEW: no readable A:/SL/Snnnn_kk.THM preview */
    Q8_E_NORAW = 0x10D,   /* LAB: the selected photo has a JPEG but no CR2 */
    Q8_E_PHOTO = 0x10E,   /* LAB: the selected photo's folder or file is not on the card */
    Q8_E_PREVIEW = 0x10F, /* LAB: the CR2 has no readable 384x256 IFD2 preview */
    Q8_E_DCF = 0x110,     /* LAB export: no free DCF number below the folder's highest */
    Q8_E_EXPORT = 0x111,  /* LAB export: the DCIM copy failed (card full?); removed, A:/SL kept */
    Q8_E_AMBIG = 0x112,   /* LAB: two CR2 files share the photo's number in its folder */
    Q8_E_DISPLAY = 0x113, /* LAB: preview repaint did not complete on screen */
    Q8_E_CUBE = 0x114     /* invalid or unreadable LOOK.SL3 */
};

/* Q8 Develop Lab state shared by main.c (sl_task job) and ui.c (CtrlSrv commands, GUI
 * paint), in module BSS. While show is set the panel paints q7_thumb as packed 4-bit
 * palette indices (two screen pixels per byte) under the lab's own palette. */
typedef struct {
    volatile uint8_t show;      /* panel shows the colour preview (palette is the lab's) */
    volatile uint8_t selection; /* stock and Glitch settings requested by CtrlSrv */
    volatile uint8_t shown;     /* complete selection on screen, 0xFF: none yet */
    volatile uint8_t commit;    /* SET accepted for the shown selection */
    volatile uint8_t rendering; /* blocks SET while a new preview is being drawn */
    volatile uint8_t field;     /* INFO cycles STOCK, GLITCH, SYNC, COLOR */
    volatile uint8_t phase;     /* Q8_PH_* */
    volatile uint8_t latest;    /* 1: the photo is the newest CR2 (no playback selection) */
    uint16_t dir, file;         /* source DCF folder and file numbers */
    volatile uint16_t out_file; /* DCIM export file number (same folder), 0: none */
    volatile uint32_t t_first;  /* ms from job start to the first preview on screen */
    volatile uint32_t t_switch; /* ms from the last dial to its preview on screen */
    volatile uint32_t renders;  /* previews rendered this session */
    volatile uint32_t render_gen;  /* generation of q7_thumb awaiting paint */
    volatile uint32_t painted_gen; /* generation fully painted by paint_lab */
    volatile uint8_t cube_ready;
    volatile uint8_t full;       /* COLOR FULL requested: the photo on Canon's image plane */
    volatile uint8_t shown_full; /* the shown preview is on the image plane (palette entry 2
                                  * transparent over it); 0: the 16-colour overlay preview */
} q8_lab_state;
enum { Q8_PH_PREVIEW = 1u, Q8_PH_DEVELOP = 2u, Q8_PH_EXPORT = 3u, Q8_PH_DONE = 4u };
extern q8_lab_state q8_lab;
enum {
    Q8_LAB_STOCK = 0, Q8_LAB_GLITCH = 1, Q8_LAB_SYNC = 2, Q8_LAB_COLOR = 3, Q8_LAB_FIELDS = 4,
    Q8_LAB_STOCK_MASK = 0x0F, Q8_LAB_GLITCH_SHIFT = 4, Q8_LAB_SYNC_SHIFT = 6
};

/* Persistent UI/develop state kept in resident BSS across module load/unload cycles.
 * sys[] holds the Q7b diagnostic record (Q7D_*); the module keeps display values elsewhere. */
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
    volatile uint8_t cur_tab;    /* focused Home tile, T_* */
    volatile uint8_t lv_film;    /* Live View page: 1 shows the Emulsion stock on the live
                                  * picture (module-owned; was an unused byte) */
    volatile uint8_t lv_probe;   /* Live View page: 1 arms the one-shot E1 probe; the resident runs
                                  * Q7_OP_DEVELOP once with it set when sensor cleaning starts */
    volatile uint8_t opts[9];
    volatile uint8_t dev_act;    /* Q7_ACT_DEVELOP, Q7_ACT_VIEW or Q8_ACT_LAB (module-owned) */
    volatile uint8_t diag_flags; /* Q7D_UNSAVED (module-owned) */
} q7_ui_state;
typedef char q7_ui_state_size[sizeof(q7_ui_state) == 96u ? 1 : -1];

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
    q7_ui_state *ui;             /* resident &S.ui: DEV action and Q7b diagnostic record (NULL: none) */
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
    uint32_t (*now_ms)(void);                            /* camera: Canon ms clock [0xE01C]; NULL: none */
    /* Q8 (all optional; NULL disables the feature, never a ROM call):
     * photo: the playback image's DCF folder (100..999) and file (1..9999) numbers, 0 or -1;
     * palette: program the 16-entry YUV overlay palette (SetYUVPaletteToDisplayDevice);
     * live_palette: the 64 bytes Canon last programmed (0x1B908), saved and restored. */
    int (*photo)(unsigned *dir, unsigned *file);
    void (*palette)(const uint8_t *yuv64);
    const volatile uint8_t *live_palette;
    /* image: show yuv (Q8_PLANE_* layout) on Canon's image plane, the full-colour layer under
     * the overlay; NULL restores the plane Canon had. 0 on success. NULL service: 16 colours. */
    int (*image)(const uint8_t *yuv);
};

/* Canon's image plane on the LCD (RESEARCH 4an): YUV 4:1:1, 6 bytes per 4 pixels in the
 * order U Y0 V Y1 Y2 Y3 (U, V signed), a fixed 1080-byte stride (720 px, 0xFFA12190), and a
 * 704 x 240 window (0xFFA14914 with [0x8D60] == 0, as Live View's 0xFFA09F88 passes it). */
#define Q8_PLANE_W 704u
#define Q8_PLANE_H 240u
#define Q8_PLANE_STRIDE 1080u
#define Q8_PLANE_BYTES (Q8_PLANE_STRIDE * Q8_PLANE_H)

/* Q8_OP_LV_FILM: a Live View session passes every display frame. With ui->lv_film set, the
 * frame is filtered in place through a table fitted from the Emulsion settings (stock,
 * highlights, contrast); the table lives in `work` and is refitted only when those change.
 * Returns 0 (preview off, frame untouched), 1 (filtered), 2 (refitted, then filtered) or
 * Q7_E_ABI for a bad argument. No Canon call, no card access, no allocation. */
#define Q8_LV_WORK (96u * 1024u)
typedef struct {
    const q7_ui_state *ui;
    uint8_t *frame;              /* YUV 4:2:2 pixel pairs, 4 bytes each */
    uint32_t pairs;
    uint32_t layout;             /* 0 Y0 U Y1 V, 1 U Y0 V Y1 (engine/src/lv_film.h) */
    uint32_t range;              /* 0 full-range YUV, 1 video range (16..235) */
    void *work;                  /* Q8_LV_WORK bytes, 8-byte aligned, kept by the session */
} q8_lv_arg;
int q8_lv_film(q8_lv_arg *a);

/* Canon heap bounds and reserve checks shared by development and Live View. */
void *q7_alloc_workspace(const q7_services *svc, size_t total, uint8_t **bounce_out,
                         void **arena_out);

/* E1 Live View probe (lvprobe.c): q7_main runs it instead of a develop while ui->lv_probe is
 * set; q7_main disarms lv_probe first. It posts Canon's own Live View start and stop through PostMainMessage
 * during Canon's sensor cleaning, and records A:/SL/LVPRBnn.BIN. Camera only (services NULL). */
int q8_lv_probe(q7_ctx *ctx, const q7_services *svc);

int q7_entry(unsigned op, void *arg);
int q7_main(q7_ctx *ctx);
int q7_menu_cmd(q7_cmd_arg *a);
unsigned q7_prep_draw(q7_prep_arg *a);
void q7_paint_row(const q7_paint_arg *a);
void q7_paint_screen_row(const q7_paint_arg *a);

/* Preview state shared by main.c (develop/VIEW) and ui.c (rendering), in module BSS. */
extern uint8_t q7_thumb[Q7_THUMB_H][Q7_THUMB_W];
extern volatile uint32_t q7_thumb_out;  /* BCD of the output q7_thumb shows; 0: none */
extern volatile uint8_t q7_viewing;     /* 1: the panel shows q7_thumb */
/* ui.c: (light * 0x11) << 8 | dark * 0x11 for two visible neutral live-palette inks, else 0. */
unsigned q7_visible_inks(void);
int q8_theme_visible(void);
int q8_theme_begin(void);
int q8_view_palette(int on);
int q8_view_color_visible(void);
extern uint8_t q8_view_packed[Q7_THUMB_H][Q7_THUMB_W];
#endif
