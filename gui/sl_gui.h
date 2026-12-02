/* sl_gui.h - Portable C Silver Lantern GUI model and renderer.
 *
 * Host-only reference port of the approved Python GUI simulator.
 * Bounded rectangle rendering into a fixed 320x240 RGB buffer.
 * No heap allocation in render/model paths. No camera/payload dependencies.
 *
 * Part of Silver Lantern.
 */
#ifndef SL_GUI_H
#define SL_GUI_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Display ---- */
#define SL_GUI_WIDTH   320
#define SL_GUI_HEIGHT  240
#define SL_GUI_BPP     3
#define SL_GUI_FB_SIZE (SL_GUI_WIDTH * SL_GUI_HEIGHT * SL_GUI_BPP)

/* ---- Logical input events (AGENTS.md hardware model) ---- */
typedef enum {
    SL_GUI_UP = 0,
    SL_GUI_DOWN = 1,
    SL_GUI_SET = 2,
    SL_GUI_BACK = 3
} sl_gui_event_t;

/* ---- Capability names ---- */
#define SL_GUI_CAP_LIVE_VIEW 0
#define SL_GUI_CAP_FUSION    1
#define SL_GUI_CAP_COUNT     2

/* ---- Screen kinds ---- */
typedef enum {
    SL_GUI_SCREEN_HOME = 0,
    SL_GUI_SCREEN_TILE = 1,
    SL_GUI_SCREEN_DETAIL = 2
} sl_gui_screen_t;

/* ---- Item kinds ---- */
typedef enum {
    SL_GUI_ITEM_CHOICE = 0,
    SL_GUI_ITEM_TOGGLE = 1,
    SL_GUI_ITEM_ACTION = 2,
    SL_GUI_ITEM_INFO = 3
} sl_gui_item_kind_t;

/* ---- Limits ---- */
#define SL_GUI_MAX_TILES        6
#define SL_GUI_MAX_ITEMS        6
#define SL_GUI_MAX_OPTIONS      16
#define SL_GUI_VISIBLE_SETTINGS 5
#define SL_GUI_STATUS_LEN       128

/* ---- RGB color ---- */
typedef struct { uint8_t r, g, b; } sl_gui_color_t;

/* ---- Help content ---- */
typedef struct {
    const char *what;
    const char *when;
    const char *affects;
    const char *tradeoffs;
    const char *unavailable; /* may be "" */
} sl_gui_help_t;

/* ---- Setting item ---- */
typedef struct {
    const char *key;
    const char *label;
    sl_gui_item_kind_t kind;
    int value_index;                 /* choice: index into options, toggle: 0/1 */
    int value_int;                   /* for toggle: 0/1; for info/action unused */
    const char *const *options;      /* choice options */
    int option_count;
    int capability;                  /* -1 = always available, else SL_GUI_CAP_* */
    const char *capability_note;
    const char *description;
    sl_gui_help_t help;
    int host_only;                   /* 1 = host-only/disconnected */
} sl_gui_item_t;

/* ---- Tile screen ---- */
typedef struct {
    const char *tile_id;
    const char *title;
    sl_gui_item_t items[SL_GUI_MAX_ITEMS];
    int item_count;
    int selected;
    int scroll;
} sl_gui_tile_screen_t;

/* ---- Tile ---- */
typedef struct {
    const char *id;
    const char *label;
    const char *description;
} sl_gui_tile_t;

/* ---- Live View state ---- */
typedef struct {
    int supported;       /* 0 on EOS 30D */
    const char *reason;
} sl_gui_live_view_t;

/* ---- GUI application state ---- */
typedef struct {
    sl_gui_tile_t tiles[SL_GUI_MAX_TILES];
    int tile_count;
    sl_gui_screen_t screen;
    int home_index;
    int home_focus;       /* 0..tile_count-1 = tile, tile_count = Live View */
    int active_tile;      /* index into tiles/screens, -1 = none */
    int detail_key;       /* index into active screen items, -1 = none */
    sl_gui_live_view_t live_view;
    int capabilities[SL_GUI_CAP_COUNT];
    char status[SL_GUI_STATUS_LEN];
    sl_gui_tile_screen_t screens[SL_GUI_MAX_TILES];
} sl_gui_app_t;

/* ---- Model API ---- */
void sl_gui_init(sl_gui_app_t *app);
/* Return to the home screen without changing any setting values.
 * Used when the menu is reopened after another UI owned the display. */
void sl_gui_reset_navigation(sl_gui_app_t *app);
const char *sl_gui_handle_event(sl_gui_app_t *app, sl_gui_event_t ev);
const char *sl_gui_activate_live_view(sl_gui_app_t *app);

/* Queries */
sl_gui_screen_t sl_gui_get_screen(const sl_gui_app_t *app);
int sl_gui_is_live_view_focused(const sl_gui_app_t *app);
const sl_gui_tile_screen_t *sl_gui_get_active_screen(const sl_gui_app_t *app);
sl_gui_tile_screen_t *sl_gui_get_active_screen_mut(sl_gui_app_t *app);
const sl_gui_item_t *sl_gui_get_detail_item(const sl_gui_app_t *app);
sl_gui_item_t *sl_gui_get_detail_item_mut(sl_gui_app_t *app);
const sl_gui_item_t *sl_gui_find_item(const sl_gui_app_t *app, const char *tile_id, const char *key);
sl_gui_item_t *sl_gui_find_item_mut(sl_gui_app_t *app, const char *tile_id, const char *key);

int sl_gui_item_is_available(const sl_gui_app_t *app, const sl_gui_item_t *item);
const char *sl_gui_item_unavailable_reason(const sl_gui_app_t *app, const sl_gui_item_t *item);
/* Writes display value into buf (bounded). Returns buf. */
char *sl_gui_item_display_value(const sl_gui_app_t *app, const sl_gui_item_t *item,
                                char *buf, size_t buf_size);

/* ---- Renderer backend API ---- */
/* Clipped drawing callbacks. All coordinates are in logical 320x240 space.
 * The renderer clips before calling; backends receive only in-bounds regions.
 * No full framebuffer is required - backends may stream to a display. */
typedef struct {
    void *ctx;
    /* Fill clipped solid rectangle [x0..x1] x [y0..y1] inclusive. */
    void (*fill_rect)(void *ctx, int x0, int y0, int x1, int y1, sl_gui_color_t color);
    /* Write clipped horizontal RGB888 pixel span at (x,y), length pixels. */
    void (*blit_span)(void *ctx, int x, int y, const uint8_t *rgb888, int length);
} sl_gui_backend_t;

/* One logical row of the read-only R-78 status menu, indexed by its two colours. */
#define SL_GUI_R78_PANEL_WIDTH 192
#define SL_GUI_R78_PANEL_HEIGHT 48
void sl_gui_render_r78_panel_row(int y, uint8_t row[SL_GUI_R78_PANEL_WIDTH],
                                 uint8_t background, uint8_t foreground);

/* Render through backend callbacks. No framebuffer required. */
void sl_gui_render(const sl_gui_app_t *app, const sl_gui_backend_t *backend);

/* Render into a 320x240 RGB888 buffer. Buffer must be SL_GUI_FB_SIZE bytes.
 * Preserved host backend: wraps the buffer in an RGB888 span backend. */
void sl_gui_render_rgb(const sl_gui_app_t *app, uint8_t *rgb);

/* Write a PPM (P6) file. Returns 0 on success, -1 on error. */
int sl_gui_write_ppm(const char *path, const uint8_t *rgb, int width, int height);

/* Render and write PPM. Returns 0 on success. */
int sl_gui_render_ppm(const sl_gui_app_t *app, const char *path);

/* ---- Memory/size reporting ---- */
typedef struct {
    size_t sizeof_app;
    size_t sizeof_tile_screen;
    size_t sizeof_item;
    size_t framebuffer_rgb888;
    size_t framebuffer_rgb565;
    size_t font_bytes;
    size_t icon_bytes;
    /* Renderer scratch/state (no full framebuffer required). */
    size_t render_scratch_bytes;   /* max transient stack/scratch used by render path */
    size_t render_state_bytes;     /* static read-only renderer state (font+icons+palette) */
} sl_gui_memory_report_t;

sl_gui_memory_report_t sl_gui_memory_report(void);

#ifdef __cplusplus
}
#endif

#endif /* SL_GUI_H */
