/* Q7 staged module entry point (A:/SL/ENGINE.BIN).
 * Runs inside Canon's app heap while the resident AUTOEXEC.BIN holds the CF session
 * (CfProtectOn + SRec_Cf parked). Discovers the newest CR2 original(s) in A:/DCIM,
 * allocates a bounded workspace leaving >= Q7_CANON_RESERVE free for Canon, streams
 * CR2 -> JPEG via a 32-byte-isolated uncached bounce buffer into an exclusive new
 * A:/SL/Snnnn_kk.JPG file, and never modifies or deletes any original CR2.
 * Before every card I/O and every developed row it calls ctx->check(); if the session
 * is lost it makes zero further card calls.
 * Q7b adds: a diagnostic record of the first non-GO check (q7.h Q7D_*), saved to
 * A:/SL/Q7DIAGkk.TXT by the next job; a 288x170 luma preview of the developed rows
 * written beside the JPEG as Snnnn_kk.THM; and the VIEW action that shows it.
 * Q8 adds the Develop Lab (Q8_ACT_LAB): the playback photo's CR2 (or the newest CR2),
 * a colour preview per stock from its IFD2 (lab.c) under the lab's own overlay palette,
 * then on SET the full develop of that CR2 and a copy into its DCF folder under a free
 * number below the folder's highest, so Canon's next capture number is unchanged.
 * GPLv2. Part of Silver Lantern. */
#include "q7.h"
#include "develop.h"
#include "lab.h"
#include "render.h"
#include "sl_30d_memmap.h"
#include <string.h>

#define WORD(addr) (*(volatile uint32_t *)(uintptr_t)(addr))
#define BYTE(addr) (*(volatile uint8_t *)(uintptr_t)(addr))
#define Q7_BOUNCE_BYTES 4096u
#define Q7_PATH_MAX 192u
#define Q7_THM_HEADER 16u
#define Q8_THM_COLOR 0x31565559u /* YUV1 extension after the original SLT1 luma samples */

/* Canon EOS 30D 1.0.6 ROM entry words verified before any camera call (RESEARCH §4ac, §4ad). */
static const uint32_t MODULE_ROM_WORDS[][2] = {
    {0xFFAAEBA4u, 0xE3A02F69u}, /* FIO_OpenFile: mov r2, #0x1a4 */
    {0xFFAAEBB4u, 0xE3A01F69u}, /* FIO_CreateFile: mov r1, #0x1a4 */
    {0xFFAAEBC4u, 0xE52DE004u}, /* FIO_RemoveFile */
    {0xFFAAEBC8u, 0xEB0260CEu}, /*   bl remove */
    {0xFFAAEBDCu, 0xE52DE004u}, /* FIO_ReadFile */
    {0xFFAAEBE4u, 0xEA02603Au}, /*   b read */
    {0xFFAAEBE8u, 0xE52DE004u}, /* FIO_SeekFile */
    {0xFFAAEBF0u, 0xEA025FE6u}, /*   b lseek */
    {0xFFAAEBF4u, 0xE52DE004u}, /* FIO_WriteFile */
    {0xFFAAEBFCu, 0xEA026016u}, /*   b write */
    {0xFFAAEC00u, 0xE52DE004u}, /* FIO_CloseFile */
    {0xFFAAEC04u, 0xEB02606Fu}, /*   bl close */
    {0xFFAAEC18u, 0xE92D4010u}, /* FIO_GetFileSize */
    {0xFFB4A324u, 0xE92D4070u}, /* opendir */
    {0xFFB4A2F8u, 0xE92D4010u}, /* readdir */
    {0xFFB4A2C0u, 0xE92D4030u}, /* closedir */
    {SL_MM_FN_ALLOC, 0xE52DE004u},
    {SL_MM_FN_FREE,  0xE52DE004u},
    {0xFFB2FEF4u, 0xE51F10C4u}, /* DC_CLEAN_INV_ALL */
    {0xFFB2FF18u, 0xEE070F5Eu}, /*   mcr p15, 0, r0, c7, c14, 2 */
    {0xFFB1EC24u, 0xE5963008u}, /* GetCurrentTime: ldr r3, [r6, #8] (ms clock [0xE01C]) */
    {0xFFB1EC38u, 0x0000E014u}, /*   literal: timer block 0xE014 */
    {0xFFB1F080u, 0xE584C008u}, /* tick callback: str ip, [r4, #8] (ms += 1e9/rate/1e6) */
    {0xFF825C98u, 0xE3A00261u}, /* GuiMainTask case 3: mov r0, #0x10000006 (RTC minute tick) */
    {0xFF82EF7Cu, 0xEBFFF01Au}, /* Menu 1 s clock timer 0xFF82EF54: bl 0xFF82AFEC */
    {0xFF850C54u, 0xE3540261u}, /* MnMainApp Menu handler: cmp r4, #0x10000006 */
    /* Q8 Develop Lab (RESEARCH 4ag) */
    {0xFF84144Cu, 0xE59F3004u}, /* playback image id getter: ldr r3, =0x4198 */
    {0xFF841454u, 0xE1A0F00Eu}, /*   mov pc, lr */
    {0xFFAA092Cu, 0xE92D4030u}, /* GetFileNumFromDcfID */
    {0xFFAA0974u, 0xE3A00019u}, /*   mov r0, #0x19 (message 0x19) */
    {0xFFAA0990u, 0xFFA9F134u}, /*   literal "[DCF] GetFileNumFromDcfID" */
    {0xFFAA0994u, 0xE92D4030u}, /* GetDirNumFromDcfID */
    {0xFFAA09DCu, 0xE3A0001Au}, /*   mov r0, #0x1a (message 0x1a) */
    {0xFFAA09F8u, 0xFFA9F150u}, /*   literal "[DCF] GetDirNumFromDcfID" */
    {0xFFA1173Cu, 0xE92D4FF0u}, /* SetYUVPaletteToDisplayDevice */
    {0xFFA11740u, 0xE3A01005u}, /*   mov r1, #5 */
    /* Image plane (RESEARCH 4an): the playback/Live View VRAM display calls. */
    {0xFFA12F08u, 0xE92D4FF0u}, /* set image plane (buf, x, y, w, h, cb, arg) */
    {0xFFA12F30u, 0xEB000677u}, /*   bl 0xFFA14914 (display geometry) */
    {0xFFA13050u, 0x0001BAECu}, /*   literal: pending buffer address */
    {0xFFA12BC0u, 0xE92D4070u}, /* commit display registers */
    {0xFFA13074u, 0xE52DE004u}, /* image layer state 2 (0x0A) */
    {0xFFA1309Cu, 0x00008B38u}, /*   literal: layer request */
    {0xFFA14830u, 0xE59F3024u}, /* layer 0xF5 writer */
    {0xFFA14958u, 0x00008D60u}, /*   literal: TV-out flag */
    {0xFFB21D50u, 0xE92D4010u}  /* SleepTask(ms) */
};

enum {
    CANON_TIMER = 0xE014u,       /* [0xE014] == 0: timer running; [0xE01C]: milliseconds */
    CANON_MS = 0xE01Cu,
    CF_PROTECT_GEN = 0x1BECu,
    GUI_MODE = 0x1E90u,
    CTRL_COMMAND_HOLD = 0x597Cu,
    GUI_HALF_HEIGHT = 0x5C2Cu,
    GUI_WINDOW_HEAD = 0x5C48u,
    GUI_BLIT_SUSPENDED = 0x5C6Cu,
    GUI_SUSPENDED = 0x5C74u,
    LCD_ON = 0x8D68u,
    LCD_DISABLED = 0x8E78u,
    MAIN_STATE = 0x27160u,
    SHUTTER_STATE = 0x286C0u,
    CAPTURE_FLAG = 0x286E0u,
    SHOOT_SHUTDOWN = 0x2CA20u,
    PLAY_IMAGE_ID = 0x4198u,     /* current playback DCF id (getter 0xFF84144C) */
    DCF_MANAGER = 0xD198u,       /* DCF manager object; its calls assert when it is NULL */
    LIVE_YUV_PALETTE = 0x1B908u, /* 16 x {flag,Y,U,V} Canon last programmed */
    PLANE_ADDR = 0x1BAECu,       /* image plane buffer, x, y, w, h (0xFFA12F08 stores them) */
    PLANE_LAYER = 0x8D66u,       /* byte: 0xF5 after playback's request, 0x0A after state 2 */
    DISPLAY_TV = 0x8D60u         /* nonzero: video out, not the LCD */
};

static uint32_t canon_now_ms(void) {
    return WORD(CANON_TIMER) == 0 ? WORD(CANON_MS) : 0;
}

/* Q8: DCF numbers of the image playback shows (or last showed). Both ROM calls send a
 * synchronous message to the DCF manager under its own semaphore (RESEARCH 4ag). */
static int canon_photo(unsigned *dir, unsigned *file) {
    if (!WORD(DCF_MANAGER)) return -1;
    uint32_t id = ((uint32_t (*)(void))0xFF84144Cu)();
    if (id == 0u || id == 0xFFFFFFFFu) return -1;
    unsigned d = ((unsigned (*)(uint32_t))0xFFAA0994u)(id);
    unsigned f = ((unsigned (*)(uint32_t))0xFFAA092Cu)(id);
    if (d < 100u || d > 999u || f < 1u || f > 9999u) return -1;
    *dir = d;
    *file = f;
    return 0;
}

/* Full colour: hand Canon's image plane our buffer exactly as playback does (0xFFA12F08 then
 * the commit 0xFFA12BC0), and put back the buffer, window and layer state Canon had. Refused
 * (16 colours) on video out, with the LCD off, or before Canon has ever set the plane, since
 * the plane could then not be returned to a buffer Canon owns. Restore returns nonzero while
 * Canon may still scan our buffer out: the caller must then never free it. */
typedef int (*plane_set_t)(uintptr_t, unsigned, unsigned, unsigned, unsigned, void *, void *);
static struct { uint32_t w[5], ours; uint8_t layer, saved; } g_plane;

static int canon_image(const uint8_t *yuv) {
    plane_set_t set = (plane_set_t)0xFFA12F08u;
    if (yuv) {
        if (WORD(DISPLAY_TV) || WORD(LCD_ON) != 1u || WORD(LCD_DISABLED)) return -1;
        /* (Re)save Canon's state on first use and whenever Canon latched its own frame since. */
        unsigned first = !g_plane.saved || WORD(PLANE_ADDR) != g_plane.ours;
        if (first) {
            uint8_t layer = *(volatile uint8_t *)PLANE_LAYER;
            if (!WORD(PLANE_ADDR) || (layer != 0xF5u && layer != 0x0Au)) return -1;
            for (unsigned i = 0; i < 5u; ++i) g_plane.w[i] = WORD(PLANE_ADDR + 4u * i);
            g_plane.layer = layer;
            g_plane.saved = 1;
        }
        ((void (*)(void))0xFFB2FEF4u)();   /* the display reads SDRAM, not the D-cache */
        if (set((uintptr_t)yuv | 0x10000000u, 0, 0, Q8_PLANE_W, Q8_PLANE_H, 0, 0) != 0) {
            if (first) g_plane.saved = 0;   /* Canon's plane is untouched */
            return -1;
        }
        g_plane.ours = (uintptr_t)yuv | 0x10000000u;
        ((void (*)(void))0xFFA12BC0u)();
        return 0;
    }
    if (!g_plane.saved) return 0;
    g_plane.saved = 0;
    /* Canon latched its own frame meanwhile (e.g. playback): keep it, never the stale one. */
    if (WORD(PLANE_ADDR) == g_plane.ours) {
        if ((WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN)) return 1;
        if (set(g_plane.w[0], g_plane.w[1], g_plane.w[2], g_plane.w[3], g_plane.w[4], 0, 0) != 0)
            return 1;
        if (g_plane.layer == 0x0Au) ((void (*)(void))0xFFA13074u)();
        ((void (*)(void))0xFFA12BC0u)();
    }
    ((int (*)(int))0xFFB21D50u)(50);      /* three frames: the scan-out has left our buffer */
    return 0;
}

static const q7_services CANON_SERVICES = {
    .root         = "A:",
    .open         = (int (*)(const char *, int, int))0xFFAAEBA4u,
    .read         = (int (*)(int, void *, int))0xFFAAEBDCu,
    .seek         = (int (*)(int, int, int))0xFFAAEBE8u,
    .close        = (int (*)(int))0xFFAAEC00u,
    .size         = (int (*)(const char *, uint32_t *))0xFFAAEC18u,
    .create       = (int (*)(const char *, int))0xFFAAEBB4u,
    .write        = (int (*)(int, const void *, int))0xFFAAEBF4u,
    .remove       = (int (*)(const char *))0xFFAAEBC4u,
    .opendir      = (void *(*)(const char *))0xFFB4A324u,
    .readdir      = (const char *(*)(void *))0xFFB4A2F8u,
    .closedir     = (int (*)(void *))0xFFB4A2C0u,
    .alloc        = (void *(*)(unsigned))SL_MM_FN_ALLOC,
    .free         = (void (*)(void *))SL_MM_FN_FREE,
    .dcache_flush = (void (*)(void))0xFFB2FEF4u,
    .uncached     = 0x10000000u,
    .heap         = SL_MM_APP_HEAP_ID_ADDR,
    .reserve      = Q7_CANON_RESERVE,
    .max_arena    = 0,
    .now_ms       = canon_now_ms,
    .photo        = canon_photo,
    .palette      = (void (*)(const uint8_t *))0xFFA1173Cu,
    .live_palette = (const volatile uint8_t *)LIVE_YUV_PALETTE,
    .image        = canon_image
};

typedef struct {
    const q7_services *svc;
    q7_ctx *ctx;
    q7_ui_state *ui;          /* NULL: no diagnostic record, no DEV action */
    uint8_t *bounce;          /* uncached alias on camera; normal pointer on POSIX */
    int in_fd[4];
    uint64_t pos[4];
    int out_fd;
    unsigned frames;
    unsigned cur_row;
    unsigned max_row;
    int lost;
    int cancelled;
    int io_err;
    int event;                /* the diagnostic event is recorded */
    int prepass;              /* Q7D_T_PREPASS is recorded */
    uint32_t t0, cmd0, draw0;
    int th_ready;
    unsigned th_band, th_rows;
    uint32_t th_acc[Q7_THUMB_W][3];
    uint8_t *th_rgb;
    uint16_t th_bound[Q7_THUMB_W + 1u];
    char folder[9];
    char cr2_name[4][13];
    uint16_t cr2_num[4];
    char path[Q7_PATH_MAX];
    char out_path[Q7_PATH_MAX];
    /* Q8 lab: the photo resolved before the job, and its folder's DCF numbers in use. */
    int resolved;
    uint8_t bend;
    unsigned dcf_max;
    uint8_t dcf_used[10000u / 8u + 1u];
    char dcim_path[Q7_PATH_MAX];
} q7_io;

/* Confined to module BSS (zeroed by q7_relocate on every load) to keep sl_task stack tiny. */
static q7_io g_io;
static sl_lut3d_rows g_cube;
uint8_t q7_thumb[Q7_THUMB_H][Q7_THUMB_W];
volatile uint32_t q7_thumb_out;
volatile uint8_t q7_viewing;
uint8_t q8_view_packed[Q7_THUMB_H][Q7_THUMB_W];
static uint8_t view_palette[64], view_saved[64];
static int view_has_color, view_armed;

static int rom_ok(void) {
    for (unsigned i = 0; i < sizeof MODULE_ROM_WORDS / sizeof MODULE_ROM_WORDS[0]; ++i)
        if (WORD(MODULE_ROM_WORDS[i][0]) != MODULE_ROM_WORDS[i][1]) return 0;
    return 1;
}

/* GUI_DESIGN_SPEC palette in full-range BT.601. Leave the unused Canon entries alone. */
static const uint8_t THEME_YUV[][3] = {
    {30, 130, 127}, {43, 131, 126}, {57, 132, 126}, {76, 133, 125},
    {216, 130, 127}, {160, 132, 125}, {166, 75, 161}, {102, 96, 149},
    {111, 114, 170}, {133, 115, 111}, {139, 140, 107}, {60, 113, 138}
};
static uint8_t theme_stock[64], theme_live[64];
static int theme_armed, theme_attempted;

static int palette_matches(const volatile uint8_t *live, const uint8_t *want) {
    for (unsigned i = 0; i < 64u; ++i)
        if (live[i] != want[i]) return 0;
    return 1;
}

int q8_theme_visible(void) {
    return theme_armed && palette_matches(CANON_SERVICES.live_palette, theme_live);
}

int q8_theme_begin(void) {
    const q7_services *svc = &CANON_SERVICES;
    if (theme_attempted) return q8_theme_visible();
    if (!rom_ok() || !q7_visible_inks()) return 0;
    uint8_t flag = 0;
    for (unsigned i = 0; i < sizeof theme_stock; ++i) {
        theme_stock[i] = theme_live[i] = svc->live_palette[i];
        if (!(i & 3u) && theme_live[i] > flag) flag = theme_live[i];
    }
    if (flag < 0xF0u) return 0;
    theme_attempted = 1;
    for (unsigned i = 0; i < sizeof THEME_YUV / sizeof THEME_YUV[0]; ++i) {
        theme_live[i * 4u] = flag;
        memcpy(theme_live + i * 4u + 1u, THEME_YUV[i], 3u);
    }
    theme_armed = 1;
    svc->palette(theme_live);
    return q8_theme_visible();
}

int q8_view_palette(int on) {
    const q7_services *svc = &CANON_SERVICES;
    if (!on) {
        int restore = q8_view_color_visible();
        if (restore) svc->palette(view_saved);
        view_armed = 0;
        return restore;
    }
    if (!view_has_color) return 0;
    if (view_armed) return palette_matches(svc->live_palette, view_palette);
    if (!rom_ok()) return 0;
    uint8_t flag = 0;
    for (unsigned i = 0; i < 64u; ++i) {
        view_saved[i] = svc->live_palette[i];
        if (!(i & 3u) && view_saved[i] > flag) flag = view_saved[i];
    }
    if (flag < 0xF0u) return 0;
    for (unsigned i = 0; i < 64u; i += 4u) view_palette[i] = flag;
    view_armed = 1;
    svc->palette(view_palette);
    return palette_matches(svc->live_palette, view_palette);
}

int q8_view_color_visible(void) {
    return view_armed && palette_matches(CANON_SERVICES.live_palette, view_palette);
}

static uint32_t now_ms(const q7_io *io) {
    return io->svc->now_ms ? io->svc->now_ms() : 0u;
}

static const q7_resident_head *resident(const q7_ui_state *u) {
    return (const q7_resident_head *)((uintptr_t)u - Q7_UI_OFFSET);
}

/* Q7b: record the first non-GO check. Canon words are read only on the camera. */
static void diag_event(q7_io *io, int st) {
    q7_ui_state *u = io->ui;
    if (!u || io->event) return;
    io->event = 1;
    volatile uint32_t *d = u->sys;
    const q7_resident_head *h = resident(u);
    uint32_t req = u->dev_req;
    uint32_t head = st == Q7_LOST ? Q7D_LOST : ((uint32_t)st & 0xF0u) << 24;
    if (!h->window) head |= Q7D_NO_WINDOW;
    if (!(req & 1u)) head |= Q7D_EVEN_REQ;
    if (req == h->dismissed) head |= Q7D_DISMISSED;
    if (req == h->blocked_draw) head |= Q7D_BLOCKED;
    if (io->svc == &CANON_SERVICES) {
        if (WORD(LCD_ON) == 1u) head |= Q7D_LCD_ON;
        if (WORD(LCD_DISABLED)) head |= Q7D_LCD_DISABLED;
        if (WORD(GUI_SUSPENDED)) head |= Q7D_GUI_SUSPENDED;
        if (WORD(GUI_BLIT_SUSPENDED)) head |= Q7D_BLIT_SUSPENDED;
        if (BYTE(CTRL_COMMAND_HOLD)) head |= Q7D_CMD_HOLD;
        if ((WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN)) head |= Q7D_POWER_OFF;
        if (!q7_visible_inks()) head |= Q7D_NO_INK;
        uintptr_t flag = WORD(CAPTURE_FLAG);
        d[Q7D_GUI] = (uint32_t)BYTE(CF_PROTECT_GEN) << 24 | (WORD(GUI_HALF_HEIGHT) & 0xFFu) << 16 |
                     (WORD(SHUTTER_STATE) & 0xFFu) << 8 | (WORD(GUI_MODE) & 0xFFu);
        d[Q7D_CAPTURE] = (flag >= SL_MM_SYS_POOL_START && flag <= SL_MM_APP_HEAP_END - 0x14u &&
                          !(flag & 3u)) ? WORD(flag + 8u) : 0xFFFFFFFFu;
        d[Q7D_MAIN_STATE] = WORD(MAIN_STATE);
        d[Q7D_HEAD_WIN] = WORD(GUI_WINDOW_HEAD);
    }
    d[Q7D_HEAD] = head;
    d[Q7D_T_EVENT] = now_ms(io) - io->t0;
    d[Q7D_ROWS] = (io->cur_row & 0xFFFFu) << 16;
    d[Q7D_REQUEST] = u->request;
    d[Q7D_DEV_REQ] = req;
    d[Q7D_LAST_CMD] = u->last_cmd;
    d[Q7D_COUNTS] = (h->cmd_count - io->cmd0) << 16 | ((h->draw_count - io->draw0) & 0xFFFFu);
    d[Q7D_OWN_WIN] = h->window;
}

static void diag_begin(q7_io *io) {
    q7_ui_state *u = io->ui;
    io->t0 = now_ms(io);
    if (!u) return;
    for (unsigned i = 0; i < Q7D_WORDS; ++i) u->sys[i] = 0;
    io->cmd0 = resident(u)->cmd_count;
    io->draw0 = resident(u)->draw_count;
}

static void diag_end(q7_io *io, int rc) {
    q7_ui_state *u = io->ui;
    if (!u) return;
    volatile uint32_t *d = u->sys;
    d[Q7D_HEAD] = (d[Q7D_HEAD] & 0xFFFF0000u) | ((uint32_t)rc & 0xFFFFu);
    d[Q7D_ROWS] = (d[Q7D_ROWS] & 0xFFFF0000u) | (io->max_row & 0xFFFFu);
    d[Q7D_T_TOTAL] = now_ms(io) - io->t0;
    if (!io->event) {
        const q7_resident_head *h = resident(u);
        d[Q7D_COUNTS] = (h->cmd_count - io->cmd0) << 16 | ((h->draw_count - io->draw0) & 0xFFFFu);
    }
    u->diag_flags |= Q7D_UNSAVED;
}

static int poll_session(q7_io *io, unsigned row) {
    if (io->lost) return Q7_LOST;
    int st = io->ctx->check(row);
    if (st != Q7_GO) diag_event(io, st);
    if (st == Q7_LOST) { io->lost = 1; return Q7_LOST; }
    if (st != Q7_GO)   { io->cancelled = 1; return Q7_CANCEL; }
    return Q7_GO;
}

static int session_alive(q7_io *io) {
    if (io->lost) return 0;
    int st = io->ctx->check(io->cur_row);
    if (st == Q7_LOST) { diag_event(io, st); io->lost = 1; return 0; }
    return 1;
}

static int status_of(int st) { return st == Q7_LOST ? Q7_E_LOST : Q7_E_CANCEL; }

static int is_alnum_u(char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
           (c >= 'a' && c <= 'z') || c == '_';
}

static char up(char c) { return (c >= 'a' && c <= 'z') ? (char)(c - 32) : c; }

static int parse_digits(const char *s, unsigned n, unsigned *out) {
    unsigned v = 0;
    for (unsigned i = 0; i < n; ++i) {
        if (s[i] < '0' || s[i] > '9') return 0;
        v = v * 10u + (unsigned)(s[i] - '0');
    }
    *out = v;
    return 1;
}

static int join_path(char *dst, size_t cap, const char *a, const char *b,
                     const char *c, const char *d) {
    const char *parts[4] = {a, b, c, d};
    size_t pos = 0;
    for (unsigned i = 0; i < 4u && parts[i]; ++i) {
        size_t len = strlen(parts[i]);
        if (pos + (i ? 1u : 0u) + len + 1u > cap) return -1;
        if (i) dst[pos++] = '/';
        memcpy(dst + pos, parts[i], len);
        pos += len;
    }
    dst[pos] = '\0';
    return 0;
}

/* want == 0: the newest DCF folder; else the DCF folder numbered want. */
static int find_newest_folder(q7_io *io, unsigned want) {
    if (join_path(io->path, sizeof io->path, io->svc->root, "DCIM", NULL, NULL) != 0) return Q7_E_INPUT;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return status_of(st);
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned best_num = 0;
    io->folder[0] = '\0';
    for (unsigned guard = 0; guard < 1024u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return status_of(st);
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        if (strlen(name) != 8u) continue;
        unsigned num = 0;
        if (!parse_digits(name, 3u, &num) || num < 100u || num > 999u) continue;
        if (want && num != want) continue;
        int ok = 1;
        for (unsigned k = 3u; k < 8u; ++k) if (!is_alnum_u(name[k])) ok = 0;
        if (!ok) continue;
        if (num > best_num || (num == best_num && best_num && strcmp(name, io->folder) > 0)) {
            best_num = num;
            memcpy(io->folder, name, 9u);
        }
    }
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->closedir(dir);
    return best_num ? Q7_DONE : Q7_E_INPUT;
}

static int find_newest_cr2s(q7_io *io) {
    if (join_path(io->path, sizeof io->path, io->svc->root, "DCIM", io->folder, NULL) != 0)
        return Q7_E_INPUT;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return status_of(st);
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q7_E_INPUT;
    unsigned found = 0;
    for (unsigned guard = 0; guard < 10000u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return status_of(st);
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        if (strlen(name) != 12u) continue;
        if (name[8] != '.' || up(name[9]) != 'C' || up(name[10]) != 'R' || name[11] != '2')
            continue;
        int ok = 1;
        for (unsigned k = 0; k < 4u; ++k) if (!is_alnum_u(name[k])) ok = 0;
        unsigned num = 0;
        if (!ok || !parse_digits(name + 4, 4u, &num) || num == 0u) continue;
        /* Insert into descending top-N array (N = io->frames <= 4). */
        unsigned slot = found < io->frames ? found : io->frames;
        for (unsigned k = 0; k < found; ++k) {
            if (num > io->cr2_num[k] ||
                (num == io->cr2_num[k] && strcmp(name, io->cr2_name[k]) > 0)) {
                slot = k;
                break;
            }
        }
        if (slot < io->frames) {
            unsigned last = found < io->frames ? found : io->frames - 1u;
            for (unsigned k = last; k > slot; --k) {
                io->cr2_num[k] = io->cr2_num[k - 1u];
                memcpy(io->cr2_name[k], io->cr2_name[k - 1u], 13u);
            }
            io->cr2_num[slot] = (uint16_t)num;
            memcpy(io->cr2_name[slot], name, 13u);
            if (found < io->frames) found++;
        }
    }
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->closedir(dir);
    return found == io->frames ? Q7_DONE : Q7_E_INPUT;
}

static uint32_t pack_bcd(unsigned num, unsigned slot) {
    unsigned d3 = (num / 1000u) % 10u, d2 = (num / 100u) % 10u;
    unsigned d1 = (num / 10u) % 10u,   d0 = num % 10u;
    unsigned k1 = (slot / 10u) % 10u,  k0 = slot % 10u;
    return (d3 << 20) | (d2 << 16) | (d1 << 12) | (d0 << 8) | (k1 << 4) | k0;
}

/* 8.3 name "Snnnn_kk.JPG" (or .THM) from a BCD output word. */
static void bcd_name(char name[13], uint32_t bcd, const char *ext) {
    name[0] = 'S';
    for (unsigned i = 0; i < 4u; ++i) name[1 + i] = (char)('0' + ((bcd >> (20u - 4u * i)) & 15u));
    name[5] = '_';
    name[6] = (char)('0' + ((bcd >> 4) & 15u));
    name[7] = (char)('0' + (bcd & 15u));
    name[8] = '.';
    memcpy(name + 9, ext, 4u);
}

/* 1: stat or open finds path; 0: neither does; < 0: -(session status). */
static int probe_exists(q7_io *io, const char *path) {
    int st = poll_session(io, 0);
    if (st != Q7_GO) return -status_of(st);
    uint32_t sz = 0;
    if (io->svc->size(path, &sz) == 0) return 1;
    st = poll_session(io, 0);
    if (st != Q7_GO) return -status_of(st);
    int probe = io->svc->open(path, 0, 0);
    if (probe < 0) return 0;
    if (!session_alive(io)) return -Q7_E_LOST;
    io->svc->close(probe);
    return 1;
}

/* Exclusive "XXXXXXkk.EXT" (kk at [6],[7]) in A:/SL into dst. With also != NULL the
 * companion "XXXXXXkk.<also>" must be absent too, so a JPEG's preview never overwrites. */
static int pick_exclusive(q7_io *io, char name[13], char *dst, const char *also, unsigned *slot_out) {
    char alt[13];
    for (unsigned s = 0; s < 100u; ++s) {
        name[6] = (char)('0' + s / 10u);
        name[7] = (char)('0' + s % 10u);
        if (join_path(dst, Q7_PATH_MAX, io->svc->root, "SL", name, NULL) != 0)
            return Q7_E_NAME;
        int e = probe_exists(io, dst);
        if (e < 0) return -e;
        if (e) continue;
        if (also) {
            memcpy(alt, name, 9u);
            memcpy(alt + 9, also, 4u);
            if (join_path(io->path, sizeof io->path, io->svc->root, "SL", alt, NULL) != 0)
                return Q7_E_NAME;
            e = probe_exists(io, io->path);
            if (e < 0) return -e;
            if (e) continue;
        }
        *slot_out = s;
        return Q7_DONE;
    }
    return Q7_E_NAME;
}

static sl_status_t io_read_at(void *ctx, sl_file_t file, uint64_t pos,
                              void *buf, size_t n, size_t *got) {
    q7_io *io = ctx;
    *got = 0;
    if (file < 0 || (unsigned)file >= io->frames || io->in_fd[file] < 0 || pos > INT32_MAX)
        return SL_ERR_IO;
    uint8_t *dst = buf;
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, io->cur_row);
        if (st != Q7_GO) return SL_ERR_BUSY;
        if (io->pos[file] != pos + done) {
            int target = (int)(pos + done);
            if (io->svc->seek(io->in_fd[file], target, 0) != target) return SL_ERR_IO;
            io->pos[file] = pos + done;
            st = poll_session(io, io->cur_row);
            if (st != Q7_GO) return SL_ERR_BUSY;
        }
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        int rd = io->svc->read(io->in_fd[file], io->bounce, (int)chunk);
        if (rd < 0 || (size_t)rd > chunk) return SL_ERR_IO;
        if (rd == 0) break;
        memcpy(dst + done, io->bounce, (size_t)rd);
        done += (size_t)rd;
        io->pos[file] += (size_t)rd;
    }
    *got = done;
    return SL_OK;
}

/* Every write goes through the uncached bounce buffer, polled before each card call. */
static int io_write_fd(q7_io *io, int fd, const uint8_t *buf, size_t n) {
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, io->cur_row);
        if (st != Q7_GO) return -1;
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        memcpy(io->bounce, buf + done, chunk);
        int wr = io->svc->write(fd, io->bounce, (int)chunk);
        if (wr != (int)chunk) { io->io_err = 1; return -1; }
        done += chunk;
    }
    return 0;
}

static int io_write_stage(void *ctx, const uint8_t *buf, size_t n) {
    q7_io *io = ctx;
    return io_write_fd(io, io->out_fd, buf, n);
}

static int io_cancelled(void *ctx, unsigned row) {
    q7_io *io = ctx;
    io->cur_row = row;
    if (row > io->max_row) io->max_row = row;
    if (row && !io->prepass && io->ui) {
        io->prepass = 1;
        io->ui->sys[Q7D_T_PREPASS] = now_ms(io) - io->t0;
    }
    return poll_session(io, row) != Q7_GO;
}

/* Box-average the final sRGB rows into q7_thumb (BT.601 luma, gamma-encoded). */
static void thumb_flush(q7_io *io) {
    if (!io->th_rows || io->th_band >= Q7_THUMB_H) return;
    uint8_t *color = io->th_rgb ? io->th_rgb + io->th_band * Q7_THUMB_W * 3u : NULL;
    for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) {
        uint32_t n = (uint32_t)(io->th_bound[tx + 1u] - io->th_bound[tx]) * io->th_rows;
        uint32_t *a = io->th_acc[tx];
        uint32_t luma = 77u * a[0] + 150u * a[1] + 29u * a[2];
        q7_thumb[io->th_band][tx] = (uint8_t)((luma + n * 128u) / (n * 256u));
        for (unsigned ch = 0; ch < 3u; ++ch) {
            if (color) *color++ = (uint8_t)((a[ch] + n / 2u) / n);
            a[ch] = 0;
        }
    }
    io->th_rows = 0;
}

static void thumb_row(void *ctx, int y, const uint8_t *rgb, int width, int height) {
    q7_io *io = ctx;
    if (width < (int)Q7_THUMB_W || height < (int)Q7_THUMB_H || y < 0 || y >= height) return;
    if (!io->th_ready) {
        for (unsigned t = 0; t <= Q7_THUMB_W; ++t)
            io->th_bound[t] = (uint16_t)((t * (unsigned)width + Q7_THUMB_W - 1u) / Q7_THUMB_W);
        memset(io->th_acc, 0, sizeof io->th_acc);
        io->th_band = 0;
        io->th_rows = 0;
        io->th_ready = 1;
    }
    unsigned band = (unsigned)y * Q7_THUMB_H / (unsigned)height;
    if (band != io->th_band) {
        thumb_flush(io);
        io->th_band = band;
    }
    const uint8_t *p = rgb;
    for (unsigned tx = 0; tx < Q7_THUMB_W; ++tx) {
        uint32_t r = 0, g = 0, b = 0;
        for (unsigned x = io->th_bound[tx]; x < io->th_bound[tx + 1u]; ++x, p += 3) {
            r += p[0]; g += p[1]; b += p[2];
        }
        io->th_acc[tx][0] += r;
        io->th_acc[tx][1] += g;
        io->th_acc[tx][2] += b;
    }
    io->th_rows++;
    if (y == height - 1) {
        thumb_flush(io);
        io->th_band = Q7_THUMB_H;
    }
}

void *q7_alloc_workspace(const q7_services *svc, size_t total, uint8_t **bounce_out,
                         void **arena_out) {
    uintptr_t heap = 0;
    if (svc->heap) {
        heap = WORD(svc->heap);
        if (heap < SL_MM_APP_HEAP_START || heap > SL_MM_APP_HEAP_END - 0x4Cu || (heap & 3u))
            return NULL;
        uint32_t free_bytes = WORD(heap + 0x20);
        if (free_bytes > SL_MM_APP_HEAP_END - SL_MM_APP_HEAP_START ||
            free_bytes < svc->reserve || free_bytes - svc->reserve < total + 32u)
            return NULL;
    }
    void *raw = svc->alloc((unsigned)total);
    if (!raw) return NULL;
    if (svc->heap) {
        uintptr_t p = (uintptr_t)raw;
        if (p < SL_MM_APP_HEAP_START || p > SL_MM_APP_HEAP_END - total || (p & 3u))
            return NULL; /* never free an out-of-partition address */
        if (WORD(heap + 0x20) < svc->reserve) {
            svc->free(raw);
            return NULL;
        }
    }
    if (!bounce_out) {
        *arena_out = raw;
        return raw;
    }
    /* Isolate the 4 KiB bounce buffer to its own 32-byte ARM946E-S cache lines. */
    uintptr_t aligned = ((uintptr_t)raw + 31u) & ~(uintptr_t)31u;
    if (svc->dcache_flush) svc->dcache_flush();
    *bounce_out = (uint8_t *)(aligned | svc->uncached);
    *arena_out = (void *)(aligned + Q7_BOUNCE_BYTES + 32u);
    return raw;
}

/* Create dst exclusively-named file, write n bytes, close; remove it on a failed write.
 * Returns Q7_DONE, Q7_E_OUTPUT, or the session status. */
static int write_small_file(q7_io *io, const char *dst, const uint8_t *a, size_t na,
                            const uint8_t *b, size_t nb) {
    int st = poll_session(io, io->cur_row);
    if (st != Q7_GO) return status_of(st);
    int fd = io->svc->create(dst, 0x1A4);
    if (fd < 0) return Q7_E_OUTPUT;
    int bad = io_write_fd(io, fd, a, na) || (nb && io_write_fd(io, fd, b, nb));
    if (!session_alive(io)) return Q7_E_LOST;
    if (io->svc->close(fd) != 0) bad = 1;
    if (!bad) return Q7_DONE;
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->remove(dst);
    return io->cancelled ? Q7_E_CANCEL : Q7_E_OUTPUT;
}

static char hex_digit(unsigned v) { return (char)(v < 10u ? '0' + v : 'A' + v - 10u); }

/* Q7b: the previous job's record becomes one text line in A:/SL/Q7DIAGkk.TXT. */
static uint8_t g_diag_text[4u + Q7D_WORDS * 9u + 2u];

static void save_diag(q7_io *io) {
    q7_ui_state *u = io->ui;
    uint8_t *text = g_diag_text;
    unsigned n = 0;
    io->event = 1; /* a cancel while saving must not overwrite the record being saved */
    text[n++] = 'Q'; text[n++] = '7'; text[n++] = 'D'; text[n++] = '1';
    for (unsigned i = 0; i < Q7D_WORDS; ++i) {
        text[n++] = ' ';
        for (unsigned k = 0; k < 8u; ++k) text[n++] = (uint8_t)hex_digit((u->sys[i] >> (28u - 4u * k)) & 15u);
    }
    text[n++] = '\r';
    text[n++] = '\n';
    void *arena = NULL;
    void *raw = q7_alloc_workspace(io->svc, Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return;
    char name[13] = "Q7DIAG00.TXT";
    unsigned slot = 0;
    if (pick_exclusive(io, name, io->out_path, NULL, &slot) == Q7_DONE &&
        write_small_file(io, io->out_path, text, n, NULL, 0) == Q7_DONE)
        u->diag_flags &= (uint8_t)~Q7D_UNSAVED;
    io->svc->free(raw);
    io->bounce = NULL;
    io->cancelled = 0;
}

static int read_exact(q7_io *io, int fd, uint8_t *dst, size_t n);

static int cube_path_size(q7_io *io, uint32_t *bytes) {
    if (join_path(io->path, sizeof io->path, io->svc->root, "SL", "LOOK.SL3", NULL) != 0)
        return Q8_E_CUBE;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return status_of(st);
    if (io->svc->size(io->path, bytes) != 0)
        return session_alive(io) ? Q8_E_CUBE : Q7_E_LOST;
    return Q7_DONE;
}

/* The card session protects the source and the look for the entire preview/commit.
 * Return the owning allocation separately from the row sampler (which borrows it). */
static int load_cube(q7_io *io, void **storage) {
    uint32_t bytes;
    int rc = cube_path_size(io, &bytes);
    if (rc != Q7_DONE) return rc;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return status_of(st);
    int fd = io->svc->open(io->path, 0, 0);
    if (fd < 0) return session_alive(io) ? Q8_E_CUBE : Q7_E_LOST;
    uint8_t header[8];
    rc = read_exact(io, fd, header, sizeof header);
    if (rc == Q7_DONE) {
        unsigned n = header[4] | (unsigned)header[5] << 8;
        if (memcmp(header, "SL3D", 4) || header[6] || header[7] ||
            n < 2u || n > 65u || bytes != sizeof header + n * n * n * 3u) {
            rc = Q8_E_CUBE;
        } else {
            void *data = NULL;
            *storage = q7_alloc_workspace(io->svc, bytes - sizeof header, NULL, &data);
            if (!*storage) rc = Q7_E_ARENA;
            else if ((rc = read_exact(io, fd, data, bytes - sizeof header)) == Q7_DONE)
                sl_lut3d_prepare_rows(&g_cube, data, n);
        }
    }
    if (!session_alive(io)) rc = Q7_E_LOST;
    else if (io->svc->close(fd) != 0 && rc == Q7_DONE) rc = Q8_E_CUBE;
    if (rc != Q7_DONE && *storage) {
        io->svc->free(*storage);
        *storage = NULL;
    }
    return rc == Q7_E_VIEW ? Q8_E_CUBE : rc;
}

static int develop_job(q7_ctx *ctx, q7_io *io) {
    const q7_services *svc = io->svc;
    if (!q7_options_valid(ctx->options)) return SL_ERR_UNSUPPORTED;
    io->frames = q7_frames(ctx->options);

    int rc = Q7_DONE;
    if (!io->resolved) {
        rc = find_newest_folder(io, 0);
        if (rc != Q7_DONE) return rc;
        rc = find_newest_cr2s(io);
        if (rc != Q7_DONE) return rc;
    }

    char out_name[13];
    bcd_name(out_name, pack_bcd(io->cr2_num[0], 0), "JPG");
    unsigned out_slot = 0;
    rc = pick_exclusive(io, out_name, io->out_path, "THM", &out_slot);
    if (rc != Q7_DONE) return rc;

    unsigned size = io->ui ? io->ui->diag_flags & Q8_SIZE_MASK : Q8_SIZE_AUTO;
    int custom = ctx->options[0] == Q8_STOCK_CUBE;
    /* AUTO: Fast for a cube and for every Develop Lab commit (io->resolved), which on the
     * camera took 190 s at full size (card log Q7DIAG07, 2026-12-07); full for the rest. */
    int fast = io->frames == 1u &&
               (size == Q8_SIZE_FAST || (size == Q8_SIZE_AUTO && (custom || io->resolved)));
#ifdef Q8_MUTANT_FULL_LAB /* negative control for tools/q8_lab_check.py only */
    fast = io->frames == 1u && (size == Q8_SIZE_FAST || (size == Q8_SIZE_AUTO && custom));
#endif
    size_t arena_bytes = svc->max_arena ? (size_t)svc->max_arena : q7_arena_need(ctx->options, fast);
    if (!arena_bytes) return SL_ERR_UNSUPPORTED;
    size_t total_alloc = arena_bytes + Q7_BOUNCE_BYTES + 96u;
    void *arena_ptr = NULL;
    void *raw_ws = q7_alloc_workspace(svc, total_alloc, &io->bounce, &arena_ptr);
    if (!raw_ws) return Q7_E_ARENA;

    int out_created = 0;
    void *cube = NULL;
    void *thumb_data = NULL;
    void *thumb_storage = NULL;
    if (custom) {
        rc = load_cube(io, &cube);
        if (rc != Q7_DONE) goto cleanup;
    }
    thumb_storage = q7_alloc_workspace(svc, Q8_PV_RGB, NULL, &thumb_data);
    io->th_rgb = thumb_data;
    for (unsigned i = 0; i < io->frames; ++i) {
        if (join_path(io->path, sizeof io->path, svc->root, "DCIM",
                      io->folder, io->cr2_name[i]) != 0) {
            rc = Q7_E_INPUT;
            goto cleanup;
        }
        int st = poll_session(io, 0);
        if (st != Q7_GO) { rc = status_of(st); goto cleanup; }
        io->in_fd[i] = svc->open(io->path, 0, 0);
        if (io->in_fd[i] < 0) { rc = Q7_E_INPUT; goto cleanup; }
        io->pos[i] = 0;
    }

    int st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto cleanup; }
    io->out_fd = svc->create(io->out_path, 0x1A4);
    if (io->out_fd < 0) { rc = Q7_E_OUTPUT; goto cleanup; }
    out_created = 1;

    q7_request req;
    memset(&req, 0, sizeof req);
    memcpy(req.options, ctx->options, sizeof req.options);
    req.frames = (uint8_t)io->frames;
    req.bend = io->bend;
    req.fast = (uint8_t)fast;
    req.cube = cube ? &g_cube : NULL;
    req.ctx = io;
    req.read_at = io_read_at;
    req.write_stage = io_write_stage;
    req.cancelled = io_cancelled;
    req.thumb_row = thumb_row;
    q7_thumb_out = 0;
    view_has_color = 0;

    rc = q7_develop(&req, arena_ptr, arena_bytes);
    ctx->high_water = (uint32_t)req.high_water;
    if (io->lost) rc = Q7_E_LOST;
    else if (io->cancelled) rc = Q7_E_CANCEL;
    else if (io->io_err && rc != SL_OK) rc = Q7_E_OUTPUT;

cleanup:
    /* If the session was lost, make ZERO further card calls (no close, no remove). */
    if (!io->lost) {
        if (io->out_fd >= 0) {
            if (!session_alive(io)) {
                rc = Q7_E_LOST;
            } else if (svc->close(io->out_fd) != 0 && rc == Q7_DONE) {
                rc = Q7_E_OUTPUT;
            }
            io->out_fd = -1;
        }
        for (unsigned i = 0; i < io->frames; ++i) {
            if (io->in_fd[i] >= 0) {
                if (!session_alive(io)) { rc = Q7_E_LOST; break; }
                svc->close(io->in_fd[i]);
                io->in_fd[i] = -1;
            }
        }
        if (out_created && rc != Q7_DONE && !io->lost) {
            if (!session_alive(io)) rc = Q7_E_LOST;
            else svc->remove(io->out_path);
        }
    }
    if (rc == Q7_DONE) {
        uint32_t bcd = pack_bcd(io->cr2_num[0], out_slot);
        ctx->output = bcd;
        /* Preview beside the JPEG. Best effort: the JPEG stands even if this fails. */
        if (io->th_ready && io->th_band >= Q7_THUMB_H && !io->lost) {
            uint32_t hdr[Q7_THM_HEADER / 4u] = {Q7_THUMB_MAGIC, Q7_THUMB_W | Q7_THUMB_H << 16, bcd, 0};
            uint8_t *payload = &q7_thumb[0][0];
            size_t length = sizeof q7_thumb;
            /* Development is complete. Reuse its dead arena first for quantization,
             * then for the on-disk payload. The RGB thumbnail lives past the arena. */
            if (io->th_rgb && arena_bytes >= sizeof(q8_quant_work) &&
                arena_bytes >= sizeof q7_thumb + sizeof view_palette + sizeof q8_view_packed) {
                q8_quantize(arena_ptr, io->th_rgb, &q8_view_packed[0][0], view_palette, 0xFFu);
                payload = arena_ptr;
                memcpy(payload, q7_thumb, sizeof q7_thumb);
                memcpy(payload + length, view_palette, sizeof view_palette);
                length += sizeof view_palette;
                memcpy(payload + length, q8_view_packed, sizeof q8_view_packed);
                length += sizeof q8_view_packed;
                hdr[3] = Q8_THM_COLOR;
            }
            char thm_name[13];
            bcd_name(thm_name, bcd, "THM");
            if (join_path(io->path, sizeof io->path, svc->root, "SL", thm_name, NULL) == 0 &&
                write_small_file(io, io->path, (const uint8_t *)hdr, sizeof hdr, payload, length) == Q7_DONE) {
                q7_thumb_out = bcd;
                view_has_color = hdr[3] == Q8_THM_COLOR;
            }
            io->cancelled = 0;
        }
    }
    if (cube) svc->free(cube);
    if (thumb_storage) svc->free(thumb_storage);
    svc->free(raw_ws);
    io->bounce = NULL;
    return rc;
}

/* Newest A:/SL/Snnnn_kk.THM by (nnnn, kk); 0 when none. */
static uint32_t newest_thm(q7_io *io, int *status) {
    *status = Q7_DONE;
    if (join_path(io->path, sizeof io->path, io->svc->root, "SL", NULL, NULL) != 0) return 0;
    int st = poll_session(io, 0);
    if (st != Q7_GO) { *status = status_of(st); return 0; }
    void *dir = io->svc->opendir(io->path);
    if (!dir) return 0;
    uint32_t best = 0, best_key = 0;
    for (unsigned guard = 0; guard < 4096u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            *status = status_of(st);
            return 0;
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        unsigned num = 0, slot = 0;
        if (strlen(name) != 12u || up(name[0]) != 'S' || name[5] != '_' || name[8] != '.' ||
            up(name[9]) != 'T' || up(name[10]) != 'H' || up(name[11]) != 'M' ||
            !parse_digits(name + 1, 4u, &num) || !parse_digits(name + 6, 2u, &slot))
            continue;
        uint32_t key = num * 100u + slot + 1u;
        if (key > best_key) { best_key = key; best = pack_bcd(num, slot); }
    }
    if (!session_alive(io)) { *status = Q7_E_LOST; return 0; }
    io->svc->closedir(dir);
    return best_key ? best : 0;
}

static int read_exact(q7_io *io, int fd, uint8_t *dst, size_t n) {
    size_t done = 0;
    while (done < n) {
        int st = poll_session(io, 0);
        if (st != Q7_GO) return status_of(st);
        size_t chunk = n - done;
        if (chunk > Q7_BOUNCE_BYTES) chunk = Q7_BOUNCE_BYTES;
        int rd = io->svc->read(fd, io->bounce, (int)chunk);
        if (rd <= 0 || (size_t)rd > chunk) return Q7_E_VIEW;
        memcpy(dst + done, io->bounce, (size_t)rd);
        done += (size_t)rd;
    }
    return Q7_DONE;
}

/* VIEW: show the preview already in module BSS (developed or loaded during this menu
 * session), else load the newest A:/SL/Snnnn_kk.THM. The resident clears dev_out before
 * every job, so the module BSS (zeroed on each load) is the only in-session memory. */
static __attribute__((noinline)) int view_job(q7_ctx *ctx, q7_io *io) {
    uint32_t want = q7_thumb_out;
    if (want) {
        ctx->output = want;
        q7_viewing = 1;
        return Q7_DONE;
    }
    int rc = Q7_DONE;
    want = newest_thm(io, &rc);
    if (rc != Q7_DONE) return rc;
    if (!want) return Q7_E_VIEW;
    char name[13];
    bcd_name(name, want, "THM");
    if (join_path(io->path, sizeof io->path, io->svc->root, "SL", name, NULL) != 0) return Q7_E_VIEW;
    void *arena = NULL;
    void *raw = q7_alloc_workspace(io->svc, Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return Q7_E_ARENA;
    q7_thumb_out = 0;
    view_has_color = 0;
    int st = poll_session(io, 0);
    int fd = -1;
    if (st != Q7_GO) {
        rc = status_of(st);
    } else if ((fd = io->svc->open(io->path, 0, 0)) < 0) {
        rc = Q7_E_VIEW;
    } else {
        uint32_t hdr[Q7_THM_HEADER / 4u];
        rc = read_exact(io, fd, (uint8_t *)hdr, sizeof hdr);
        if (rc == Q7_DONE && (hdr[0] != Q7_THUMB_MAGIC || hdr[1] != (Q7_THUMB_W | Q7_THUMB_H << 16) ||
                              hdr[2] != want))
            rc = Q7_E_VIEW;
        if (rc == Q7_DONE) rc = read_exact(io, fd, &q7_thumb[0][0], sizeof q7_thumb);
        if (rc == Q7_DONE && hdr[3] == Q8_THM_COLOR) {
            int ext = read_exact(io, fd, view_palette, sizeof view_palette);
            if (ext == Q7_DONE)
                ext = read_exact(io, fd, &q8_view_packed[0][0], sizeof q8_view_packed);
            if (ext == Q7_DONE) view_has_color = 1;
            else if (ext != Q7_E_VIEW) rc = ext;
        }
        if (!session_alive(io)) rc = Q7_E_LOST;
        else io->svc->close(fd);
    }
    io->svc->free(raw);
    io->bounce = NULL;
    if (rc != Q7_DONE) return rc;
    q7_thumb_out = want;
    ctx->output = want;
    q7_viewing = 1;
    return Q7_DONE;
}

/* ---------------- Q8 Develop Lab ---------------- */

q8_lab_state q8_lab;
/* The unquantised 288x170 sRGB render of the stock on screen, for host tests (NULL outside). */
uint8_t *volatile q8_lab_rgb;

static int dcf_used(const q7_io *io, unsigned n) { return (io->dcf_used[n >> 3] >> (n & 7u)) & 1u; }

/* One pass over DCIM/<folder>: every DCF-named object's number (any prefix, any extension)
 * marks dcf_used and raises dcf_max; the CR2 named "XXXXnnnn.CR2" for file becomes input 0. */
static int scan_folder(q7_io *io, unsigned file, int *has_cr2, int *has_jpg) {
    *has_cr2 = *has_jpg = 0;
    int dup = 0;
    memset(io->dcf_used, 0, sizeof io->dcf_used);
    io->dcf_max = 0;
    if (join_path(io->path, sizeof io->path, io->svc->root, "DCIM", io->folder, NULL) != 0)
        return Q8_E_PHOTO;
    int st = poll_session(io, 0);
    if (st != Q7_GO) return status_of(st);
    void *dir = io->svc->opendir(io->path);
    if (!dir) return Q8_E_PHOTO;
    for (unsigned guard = 0; guard < 20000u; ++guard) {
        st = poll_session(io, 0);
        if (st != Q7_GO) {
            if (st != Q7_LOST && session_alive(io)) io->svc->closedir(dir);
            return status_of(st);
        }
        const char *name = io->svc->readdir(dir);
        if (!name) break;
        if (strlen(name) != 12u || name[8] != '.') continue;
        int ok = 1;
        for (unsigned k = 0; k < 4u; ++k) if (!is_alnum_u(name[k])) ok = 0;
        unsigned num = 0;
        if (!ok || !parse_digits(name + 4, 4u, &num) || num == 0u) continue;
        io->dcf_used[num >> 3] |= (uint8_t)(1u << (num & 7u));
        if (num > io->dcf_max) io->dcf_max = num;
        if (num != file) continue;
        char e0 = up(name[9]), e1 = up(name[10]), e2 = up(name[11]);
        if (e0 == 'C' && e1 == 'R' && e2 == '2' && *has_cr2) {
            dup = 1; /* e.g. IMG_nnnn.CR2 and _MG_nnnn.CR2: the DCF ID cannot tell them apart */
        } else if (e0 == 'C' && e1 == 'R' && e2 == '2') {
            memcpy(io->cr2_name[0], name, 13u);
            io->cr2_num[0] = (uint16_t)num;
            *has_cr2 = 1;
        } else if (e0 == 'J' && e1 == 'P' && e2 == 'G') {
            *has_jpg = 1;
        }
    }
    if (!session_alive(io)) return Q7_E_LOST;
    io->svc->closedir(dir);
#ifndef Q8_MUTANT_TAKE_FIRST /* negative control for tools/q8_lab_check.py only */
    if (dup) return Q8_E_AMBIG;
#else
    (void)dup;
#endif
    return Q7_DONE;
}

/* The playback photo (svc->photo), else the newest CR2; RAW+JPEG pairs resolve to the CR2,
 * a JPEG-only photo is Q8_E_NORAW. */
static int resolve_photo(q7_io *io) {
    unsigned dir = 0, file = 0;
    int rc;
    io->frames = 1;
    q8_lab.latest = 0;
    if (io->svc->photo && io->svc->photo(&dir, &file) == 0 && dir >= 100u && dir <= 999u &&
        file >= 1u && file <= 9999u) {
        rc = find_newest_folder(io, dir);
        if (rc == Q7_E_INPUT) return Q8_E_PHOTO;
        if (rc != Q7_DONE) return rc;
    } else {
        q8_lab.latest = 1;
        rc = find_newest_folder(io, 0);
        if (rc != Q7_DONE) return rc;
        rc = find_newest_cr2s(io);
        if (rc != Q7_DONE) return rc;
        parse_digits(io->folder, 3u, &dir);
        file = io->cr2_num[0];
    }
    q8_lab.dir = (uint16_t)dir;
    q8_lab.file = (uint16_t)file;
    int has_cr2 = 0, has_jpg = 0;
    rc = scan_folder(io, file, &has_cr2, &has_jpg);
    if (rc != Q7_DONE) return rc;
    if (!has_cr2) return has_jpg ? Q8_E_NORAW : Q8_E_PHOTO;
    io->resolved = 1;
    return Q7_DONE;
}

static int lab_cancelled(void *ctx, unsigned row) {
    /* Stay below the 64-step progress repaint threshold while still yielding every 8 rows. */
    return poll_session((q7_io *)ctx, row & 63u) != Q7_GO;
}

/* Probe + IFD2 preview workspace, kept off the small sl_task stack. */
static struct {
    sl_cr2src_t src;
    uint8_t hdr[SL_CR2SRC_HEADER];
    uint8_t saved[64], yuv[64], installed[64];
} g_lab;

static void lab_restore_palette(q7_io *io, int programmed) {
    q8_lab.show = 0;
#ifdef Q8_MUTANT_NO_RESTORE /* negative control for tools/q8_lab_check.py only */
    programmed = 0;
#endif
    if (!programmed || !io->svc->palette || !io->svc->live_palette) return;
    if (io->svc == &CANON_SERVICES &&
        ((WORD(MAIN_STATE) & 0x4040u) || WORD(SHOOT_SHUTDOWN))) return;
    /* Only undo our own programming: if Canon reprogrammed the palette since, leave it. */
    for (unsigned i = 0; i < 64u; ++i)
        if (io->svc->live_palette[i] != g_lab.installed[i]) return;
    io->svc->palette(g_lab.saved);
}

/* Preview loop. Returns Q7_DONE on SET (commit) with *selection_out, else a status. */
static int lab_preview(q7_ctx *ctx, q7_io *io, unsigned *selection_out) {
    const q7_services *svc = io->svc;
    void *arena = NULL;
    void *raw = q7_alloc_workspace(svc, sizeof(q8_preview) + 64u + Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return Q7_E_ARENA;
    q8_preview *pv = (q8_preview *)(((uintptr_t)arena + 7u) & ~(uintptr_t)7u);
    int rc = Q7_DONE, programmed = 0;
    void *cube = NULL, *plane_raw = NULL;
    q8_lab_rgb = pv->rgb;

    if (join_path(io->path, sizeof io->path, svc->root, "DCIM", io->folder, io->cr2_name[0]) != 0) {
        rc = Q8_E_PHOTO;
        goto done;
    }
    int st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto done; }
    io->in_fd[0] = svc->open(io->path, 0, 0);
    if (io->in_fd[0] < 0) { rc = Q8_E_PHOTO; goto done; }
    io->pos[0] = 0;
    sl_platform_t pf;
    memset(&pf, 0, sizeof pf);
    pf.ctx = io;
    pf.file_read_at = io_read_at;
    size_t hn = 0;
    memset(&g_lab.src, 0, sizeof g_lab.src);
    sl_status_t ss = sl_cr2src_probe(&g_lab.src, &pf, 0, g_lab.hdr, sizeof g_lab.hdr, &hn);
    if (ss == SL_OK && strcmp(g_lab.src.meta.model, "Canon EOS 30D")) ss = SL_ERR_UNSUPPORTED;
    if (ss == SL_OK) {
        q8_src_tune(&g_lab.src);
        ss = q8_preview_load(pv, &pf, 0, &g_lab.src, lab_cancelled, io);
    }
    if (io->lost || !session_alive(io)) { rc = Q7_E_LOST; goto done; }
    svc->close(io->in_fd[0]);
    io->in_fd[0] = -1;
    if (io->cancelled) { rc = Q7_E_CANCEL; goto done; }
    if (ss != SL_OK) { rc = ss == SL_ERR_UNSUPPORTED ? ss : Q8_E_PREVIEW; goto done; }

    uint32_t cube_bytes;
    rc = cube_path_size(io, &cube_bytes);
    if (rc == Q7_E_CANCEL || rc == Q7_E_LOST) goto done;
    q8_lab.cube_ready = rc == Q7_DONE;
    if (q8_lab.selection == Q8_STOCK_CUBE && !q8_lab.cube_ready) goto done;
    rc = Q7_DONE;

    uint8_t flag = 0xFFu;
    if (svc->live_palette) {
        for (unsigned i = 0; i < 64u; ++i) g_lab.saved[i] = svc->live_palette[i];
        unsigned top = 0;
        for (unsigned i = 0; i < 16u; ++i) if (g_lab.saved[i * 4u] > top) top = g_lab.saved[i * 4u];
        if (top >= 0xF0u) flag = (uint8_t)top;
    }
    /* Full colour: the photo on Canon's image plane, 32-byte aligned for the cache clean. */
    uint8_t *plane = NULL;
    if (svc->image && q8_lab.full) {
        void *data = NULL;
        plane_raw = q7_alloc_workspace(svc, Q8_PLANE_BYTES + 32u, NULL, &data);
        if (plane_raw) plane = (uint8_t *)(((uintptr_t)data + 31u) & ~(uintptr_t)31u);
    }
    if (!plane) q8_lab.full = 0;
    uint8_t o[9];
    memcpy(o, ctx->options, sizeof o);
    unsigned idle_tick = 8u;
    uint32_t t_dial = 0;
    for (;;) {
        unsigned want = q8_lab.selection;
        if (q8_lab.commit) {
            /* Paint generation alone is insufficient: Canon can reprogram the
             * hardware palette after our repaint and before the user's SET. */
            if (!programmed || !svc->live_palette ||
                !palette_matches(svc->live_palette, g_lab.installed)) {
                q8_lab.commit = 0;
                rc = Q8_E_DISPLAY;
            }
            break;
        }
        if (want != q8_lab.shown || q8_lab.full != q8_lab.shown_full) {
            q8_lab.rendering = 1;
            if (q8_lab.commit) continue;
            int fresh = want != q8_lab.shown;  /* else only COLOR changed: no re-render */
            o[0] = (uint8_t)(want & Q8_LAB_STOCK_MASK);
#ifdef Q8_MUTANT_IGNORE_STOCK /* negative control: the dial never reaches the renderer */
            o[0] = ctx->options[0];
#endif
            if (o[0] == Q8_STOCK_CUBE && !cube) {
                rc = load_cube(io, &cube);
                if (rc != Q7_DONE) break;
            }
            const sl_lut3d_rows *look = o[0] == Q8_STOCK_CUBE ? &g_cube : NULL;
            if (fresh && q8_preview_render_cube(pv, o, want >> Q8_LAB_GLITCH_SHIFT, look) != 0) { rc = SL_ERR_CORRUPT; break; }
            st = poll_session(io, 1u);
            if (st != Q7_GO) { rc = status_of(st); break; }
            q8_preview_quantize(pv, &q7_thumb[0][0], g_lab.yuv, flag);
            /* FULL: the render goes to the image plane and the photo window's one overlay
             * entry (2) turns transparent over it; Canon refusing the plane falls back to 16. */
            unsigned full = q8_lab.full && plane;
            if (full) {
                q8_plane_fill(plane, pv->rgb);
                full = svc->image(plane) == 0;
            }
            /* Canon may still hold an earlier FULL frame: hand the plane back, and if that
             * failed stop drawing into the buffer and never free it. */
            if (!full && svc->image && svc->image(NULL) != 0) plane = NULL, plane_raw = NULL;
            if (full) g_lab.yuv[2u * 4u] = 0x00u;
            else q8_lab.full = 0;
            q8_lab.shown_full = (uint8_t)full;
            uint32_t now = now_ms(io);
            if (fresh) {
                if (q8_lab.renders++ == 0) q8_lab.t_first = now - io->t0;
                else q8_lab.t_switch = now - t_dial;
            }
            uint32_t gen = q8_lab.render_gen + 1u;
            q8_lab.shown = (uint8_t)want;
            q8_lab.render_gen = gen;
            q8_lab.show = 1;
            if (io->ui) io->ui->menu_dirty = 1;
            /* Trigger a synchronous panel repaint and prove paint_lab completed every row
             * before programming Canon's overlay palette or unlocking SET. */
            st = poll_session(io, 1u);
            if (st != Q7_GO) { rc = status_of(st); break; }
#ifndef Q8_MUTANT_ALLOW_UNPAINTED_SET /* negative control only */
            if (q8_lab.painted_gen != gen) { rc = Q8_E_DISPLAY; break; }
#endif
            if (svc->palette) {
                if (svc->live_palette &&
                    !palette_matches(svc->live_palette, programmed ? g_lab.installed : g_lab.saved)) {
                    rc = Q8_E_DISPLAY;
                    break;
                }
                svc->palette(g_lab.yuv);
                memcpy(g_lab.installed, g_lab.yuv, sizeof g_lab.installed);
                programmed = 1;
            }
            st = poll_session(io, 1u);
            if (st != Q7_GO) { rc = status_of(st); break; }
            q8_lab.rendering = 0;
        }
        st = poll_session(io, idle_tick);
        idle_tick ^= 8u; /* alternates 0 and 8: yields 10 ms per poll, repaints on menu_dirty */
        if (st != Q7_GO) { rc = status_of(st); break; }
        if (q8_lab.selection != q8_lab.shown) t_dial = now_ms(io);
    }
    *selection_out = q8_lab.shown;
done:
    if (!io->lost && io->in_fd[0] >= 0 && session_alive(io)) svc->close(io->in_fd[0]);
    io->in_fd[0] = -1;
    q8_lab.rendering = 0;
    q8_lab.render_gen = 0;
    q8_lab.painted_gen = 0;
    /* before the buffer goes back to the heap; kept if Canon may still scan it out */
    if (svc->image && svc->image(NULL) != 0) plane_raw = NULL;
    q8_lab.shown_full = 0;
    if (plane_raw) svc->free(plane_raw);
    lab_restore_palette(io, programmed);
    q8_lab_rgb = NULL;
    if (cube) svc->free(cube);
    svc->free(raw);
    io->bounce = NULL;
    return rc;
}

/* Copy the developed A:/SL JPEG (io->out_path) to DCIM/<folder>/IMG_nnnn.JPG, nnnn the
 * highest free DCF number below the source (else below the folder's highest), so the
 * folder's highest number (Canon's next capture is above it) never moves. */
static int export_dcim(q7_io *io) {
    const q7_services *svc = io->svc;
    unsigned n = 0;
    for (unsigned k = io->cr2_num[0]; k > 1u && !n;) { --k; if (!dcf_used(io, k)) n = k; }
    for (unsigned k = io->cr2_num[0] + 1u; k < io->dcf_max && !n; ++k) if (!dcf_used(io, k)) n = k;
#ifdef Q8_MUTANT_ABOVE_MAX /* negative control: would move Canon's next capture number */
    n = io->dcf_max + 1u;
#endif
    if (!n) return Q8_E_DCF;
    char name[13] = "IMG_0000.JPG";
    for (unsigned i = 0; i < 4u; ++i) name[7u - i] = (char)('0' + (n / (i == 0 ? 1u : i == 1 ? 10u : i == 2 ? 100u : 1000u)) % 10u);
    if (join_path(io->dcim_path, sizeof io->dcim_path, svc->root, "DCIM", io->folder, name) != 0)
        return Q8_E_DCF;
    int e = probe_exists(io, io->dcim_path);
    if (e < 0) return -e;
    if (e) return Q8_E_DCF; /* appeared since the scan: never overwrite */

    void *arena = NULL;
    void *raw = q7_alloc_workspace(svc, Q7_BOUNCE_BYTES + 96u, &io->bounce, &arena);
    if (!raw) return Q7_E_ARENA;
    int rc = Q7_DONE, in = -1, out = -1;
    uint32_t want = 0, got = 0, copied = 0;
    int st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto free; }
    if (svc->size(io->out_path, &want) != 0 || !want) { rc = Q8_E_EXPORT; goto free; }
    st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto free; }
    in = svc->open(io->out_path, 0, 0);
    if (in < 0) { rc = Q8_E_EXPORT; goto free; }
    st = poll_session(io, 0);
    if (st != Q7_GO) { rc = status_of(st); goto close; }
    out = svc->create(io->dcim_path, 0x1A4);
    if (out < 0) { rc = Q8_E_EXPORT; goto close; }
    while (copied < want) {
        st = poll_session(io, copied >> 12);
        if (st != Q7_GO) { rc = status_of(st); break; }
        uint32_t chunk = want - copied > Q7_BOUNCE_BYTES ? Q7_BOUNCE_BYTES : want - copied;
        int rd = svc->read(in, io->bounce, (int)chunk);
        if (rd != (int)chunk) { rc = Q8_E_EXPORT; break; }
        st = poll_session(io, copied >> 12);
        if (st != Q7_GO) { rc = status_of(st); break; }
        if (svc->write(out, io->bounce, (int)chunk) != (int)chunk) { rc = Q8_E_EXPORT; break; }
        copied += chunk;
    }
close:
    if (io->lost) { rc = Q7_E_LOST; goto free; } /* zero further card calls */
    if (out >= 0) {
        if (!session_alive(io)) { rc = Q7_E_LOST; goto free; }
        if (svc->close(out) != 0 && rc == Q7_DONE) rc = Q8_E_EXPORT;
    }
    if (in >= 0) {
        if (!session_alive(io)) { rc = Q7_E_LOST; goto free; }
        svc->close(in);
    }
    if (rc == Q7_DONE && (!session_alive(io) || svc->size(io->dcim_path, &got) != 0 || got != want))
        rc = io->lost ? Q7_E_LOST : Q8_E_EXPORT;
    if (rc != Q7_DONE && out >= 0 && !io->lost && session_alive(io)) svc->remove(io->dcim_path);
    if (rc == Q7_DONE) q8_lab.out_file = (uint16_t)n;
free:
    svc->free(raw);
    io->bounce = NULL;
    return rc;
}

static __attribute__((noinline)) int lab_job(q7_ctx *ctx, q7_io *io) {
    if (!q7_options_valid(ctx->options)) return SL_ERR_UNSUPPORTED;
    memset((void *)&q8_lab, 0, sizeof q8_lab);
    q8_lab.shown = 0xFFu;
    q8_lab.full = io->svc->image != NULL;   /* COLOR starts at FULL where Canon offers it */
    q8_lab.selection = ctx->options[0];
    q8_lab.phase = Q8_PH_PREVIEW;
    q7_thumb_out = 0; /* q7_thumb now holds palette indices, not a VIEW luma preview */
    int rc = resolve_photo(io);
    if (rc != Q7_DONE) return rc;
    unsigned selection = 0;
    rc = lab_preview(ctx, io, &selection);
    if (rc != Q7_DONE) return rc;
    /* Commit the exact preview selection to a single-frame develop. */
    ctx->options[0] = (uint8_t)(selection & Q8_LAB_STOCK_MASK);
    ctx->options[5] = ctx->options[6] = 0;
    if (io->ui) io->ui->opts[0] = ctx->options[0];
    io->bend = (uint8_t)(selection >> Q8_LAB_GLITCH_SHIFT);
#ifdef Q8_MUTANT_NO_BEND_EXPORT
    io->bend = 0;
#endif
    io->frames = 1;
    q8_lab.phase = Q8_PH_DEVELOP;
    if (io->ui) { io->ui->dev_prog = 0; io->ui->menu_dirty = 1; }
    int st = poll_session(io, 1u);
    if (st != Q7_GO) return status_of(st);
    rc = develop_job(ctx, io);
    if (rc != Q7_DONE) return rc;
    q8_lab.phase = Q8_PH_EXPORT;
    io->cancelled = 0;
    if (io->ui) io->ui->menu_dirty = 1;
    rc = export_dcim(io);
    if (rc == Q7_DONE) q8_lab.phase = Q8_PH_DONE;
    return rc;
}

/* DEVELOP LATEST: develop the newest CR2 into A:/SL, then copy it into DCIM exactly as the
 * lab does, so Canon playback shows it beside the original. A failed copy is reported with
 * the lab's codes; the A:/SL JPEG stays either way. */
static __attribute__((noinline)) int latest_job(q7_ctx *ctx, q7_io *io) {
    memset((void *)&q8_lab, 0, sizeof q8_lab);
    int rc = develop_job(ctx, io);
    if (rc != Q7_DONE) return rc;
#ifndef Q8_MUTANT_NO_LATEST_EXPORT /* negative control for tools/q8_lab_check.py only */
    unsigned dir = 0;
    parse_digits(io->folder, 3u, &dir);
    q8_lab.dir = (uint16_t)dir;
    q8_lab.file = io->cr2_num[0];
    q8_lab.latest = 1;
    int has_cr2 = 0, has_jpg = 0;
    rc = scan_folder(io, io->cr2_num[0], &has_cr2, &has_jpg);
    /* Two CR2s sharing the number only matter for picking a source; the used-number set is
     * complete either way, and the newest-CR2 scan already chose one by name. */
    if (rc == Q8_E_AMBIG) rc = Q7_DONE;
    if (rc != Q7_DONE) return rc;
    io->cancelled = 0;
    rc = export_dcim(io);
#endif
    return rc;
}

int __attribute__((section(".text.q7_entry"))) q7_entry(unsigned op, void *arg) {
    if (op == Q7_OP_THEME_OFF) {
        if (!(WORD(MAIN_STATE) & 0x4040u) && !WORD(SHOOT_SHUTDOWN)) {
            q8_view_palette(0);
            if (q8_theme_visible()) CANON_SERVICES.palette(theme_stock);
        }
        theme_armed = 0;
        return 0;
    }
    if (!arg) return Q7_E_ABI;
    if (op == Q7_OP_CMD) return q7_menu_cmd((q7_cmd_arg *)arg);
    if (op == Q7_OP_PREP) return (int)q7_prep_draw((q7_prep_arg *)arg);
    if (op == Q7_OP_PAINT) { q7_paint_row((const q7_paint_arg *)arg); return 0; }
    if (op == Q7_OP_SCREEN) { q7_paint_screen_row((const q7_paint_arg *)arg); return 0; }
    if (op == Q7_OP_DEVELOP) return q7_main((q7_ctx *)arg);
    if (op == Q8_OP_LV_FILM) return q8_lv_film((q8_lv_arg *)arg);
    return Q7_E_ABI;
}

int q7_main(q7_ctx *ctx) {
    if (!ctx || ctx->abi != Q7_ABI || !ctx->check) return Q7_E_ABI;
    ctx->output = 0;
    ctx->high_water = 0;
    const q7_services *svc = ctx->services;
    /* E1 (lvprobe.c): one-shot, disarmed before any check below can fail, so a refused
     * probe never runs again on the resident's next tick. */
    int lv_probe = ctx->ui && ctx->ui->lv_probe;
    if (lv_probe) ctx->ui->lv_probe = 0;
    if (!svc) {
        if (!rom_ok()) return Q7_E_ROM;
        q8_view_palette(0);
        svc = &CANON_SERVICES;
    } else {
        if (!svc->root || !svc->open || !svc->read || !svc->seek || !svc->close ||
            !svc->size || !svc->create || !svc->write || !svc->remove ||
            !svc->opendir || !svc->readdir || !svc->closedir || !svc->alloc || !svc->free)
            return Q7_E_ABI;
    }
    if (lv_probe) return q8_lv_probe(ctx, svc);

    memset(&g_io, 0, sizeof g_io);
    g_io.svc = svc;
    g_io.ctx = ctx;
    g_io.ui = ctx->ui;
    g_io.out_fd = -1;
    for (unsigned i = 0; i < 4u; ++i) g_io.in_fd[i] = -1;

    q7_viewing = 0;
    q7_ui_state *u = ctx->ui;
    if (u && (u->diag_flags & Q7D_UNSAVED)) save_diag(&g_io);
    g_io.event = 0;
    diag_begin(&g_io);
    if (g_io.lost) diag_event(&g_io, Q7_LOST);
    unsigned act = u ? u->dev_act : Q7_ACT_DEVELOP;
    int rc = act == Q7_ACT_VIEW ? view_job(ctx, &g_io) : act == Q8_ACT_LAB ? lab_job(ctx, &g_io)
                                                                             : latest_job(ctx, &g_io);
    diag_end(&g_io, rc);
    return rc;
}
