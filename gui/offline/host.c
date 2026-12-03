/* Host simulator adapter only. No firmware command IDs, hooks or hardware I/O. */
#include "ui.h"
#include "../sl_gui_display.h"
#include <stdlib.h>
#include <string.h>

#ifdef SL_UI_RUNTIME
#include "develop.h"
#include "sl_simpf.h"

typedef struct {
    sl_simpf_t files;
    sl_platform_t platform;
    sl_runtime_t runtime;
    UiDevelop link;
    char directory[384];
} FileDevelop;
#endif

typedef enum { SHOOT, MENU, PLAY } Stock;
typedef enum { IDLE, HALF, EXPOSE, WRITE } Capture;
typedef struct {
    Ui ui;
    sl_gui_display_t display;
    Stock stock;
    Capture capture;
    bool lcd_off, hold, shutdown;
    unsigned commands, playback_jumps, shots;
    uint32_t epoch;
    bool reference_loaded;
    uint8_t scratch[UI_ROW_BYTES];
    uint8_t display_bytes[UI_HEIGHT][UI_ROW_BYTES];
#ifdef SL_UI_RUNTIME
    FileDevelop *developer;
#endif
} Sim;

Sim *sim_new(void)
{
    Sim *s = calloc(1, sizeof(*s));
    if (s) {
        ui_init(&s->ui);
        sl_gui_display_init(&s->display);
        s->reference_loaded = true;
    }
    return s;
}
void sim_free(Sim *s)
{
#ifdef SL_UI_RUNTIME
    if (s->developer) {
        sl_rt_shutdown(&s->developer->runtime);
        free(s->developer);
    }
#endif
    free(s);
}

#ifdef SL_UI_RUNTIME
int sim_develop(Sim *s, const char *directory, const char *original, const char *output)
{
    if (s->developer || !directory || !*directory || strlen(directory) >= 384)
        return SL_ERR_INVALID_ARG;
    FileDevelop *d = calloc(1, sizeof(*d));
    if (!d) return SL_ERR_NOMEM;
    strcpy(d->directory, directory);
    sl_simpf_init(&d->files);
    d->files.storage_dir = d->directory;
    d->files.ram_budget = 512u * 1024u;
    d->files.drop_caps = SL_CAP_DISPLAY | SL_CAP_INPUT;
    d->platform = sl_simpf_platform(&d->files);
    d->platform.display_present_rect = NULL;
    d->platform.poll_input_event = NULL;
    sl_status_t st = sl_rt_init_headless(&d->runtime, &d->platform);
    if (st == SL_OK) st = ui_develop_bind(&d->link, &s->ui, &d->runtime, original, output);
    if (st != SL_OK) {
        sl_rt_shutdown(&d->runtime);
        free(d);
        return st;
    }
    s->developer = d;
    return SL_OK;
}

int sim_develop_status(const Sim *s)
{
    return s->developer ? s->developer->link.status : SL_ERR_UNSUPPORTED;
}
#endif

static bool eligible(const Sim *s)
{
    return s->stock == SHOOT && s->capture == IDLE && !s->lcd_off && !s->hold && !s->shutdown;
}

static uint32_t grant(const Sim *s)
{
    return eligible(s) && sl_gui_display_owner(&s->display) == SL_GUI_OWNER_SL
         ? s->epoch : 0;
}

static void close_window(Sim *s)
{
    sl_gui_display_grant(&s->display, SL_GUI_OWNER_STOCK);
    ui_window(&s->ui, 0);
}

static bool accept_row(void *ctx, uint32_t ticket, unsigned y, const uint8_t *row)
{
    Sim *s = ctx;
    if (!ticket || ticket != grant(s) || y >= UI_HEIGHT) return false;
    memcpy(s->display_bytes[y], row, UI_ROW_BYTES);
    return true;
}

/* Canon's handler gets one copy of every physical input. Its resulting
 * mode is sampled before the guest sees a dial, SET or JUMP notification. */
static void stock_input(Sim *s, const char *cmd)
{
    ++s->commands;
    if (s->shutdown || s->hold) return;
    if (!strcmp(cmd, "jump") && s->stock == PLAY) ++s->playback_jumps;
    if (s->capture == WRITE || s->capture == EXPOSE) return;
    if (!strcmp(cmd, "full")) { s->capture = EXPOSE; s->stock = SHOOT; }
    else if (!strcmp(cmd, "half")) s->capture = HALF;
    else if (!strcmp(cmd, "menu")) s->stock = s->stock == MENU ? SHOOT : MENU;
    else if (!strcmp(cmd, "play")) s->stock = s->stock == PLAY ? SHOOT : PLAY;
}

static bool physical(const char *cmd)
{
    static const char *const keys[] = {"jump", "cw", "ccw", "set", "menu", "play",
                                       "main-cw", "main-ccw", "half", "full", "other"};
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i)
        if (!strcmp(cmd, keys[i])) return true;
    return false;
}

static void guest_key(Sim *s, UiKey key)
{
#ifdef SL_UI_RUNTIME
    if (s->developer) {
        ui_develop_key(&s->developer->link, grant(s), key);
        return;
    }
#endif
    ui_key(&s->ui, grant(s), key);
}

static void observe(Sim *s, const char *key)
{
    if (!eligible(s)) close_window(s);
    else if (!strcmp(key, "jump")) {
        if (grant(s)) close_window(s);
        else if (s->epoch != UINT32_MAX) {
            ++s->epoch;
            sl_gui_display_grant(&s->display, SL_GUI_OWNER_SL);
            ui_window(&s->ui, s->epoch);
        }
    } else if (!strcmp(key, "cw")) guest_key(s, UI_REAR_CW);
    else if (!strcmp(key, "ccw")) guest_key(s, UI_REAR_CCW);
    else if (!strcmp(key, "set")) guest_key(s, UI_SET);
    else close_window(s);
}

static const uint8_t reference[UI_STEPS] = {
    0,17,34,51,68,85,102,119,136,153,170,187,204,221,238,255
};

static void guest_step(Sim *s)
{
#ifdef SL_UI_RUNTIME
    if (s->developer) {
        if (s->capture == IDLE && s->stock == SHOOT && !s->hold && !s->shutdown)
            ui_develop_step(&s->developer->link, grant(s));
        return;
    }
#endif
    ui_step(&s->ui, grant(s), s->reference_loaded ? reference : NULL, UI_STEPS);
}

/* Physical inputs, stock transitions and test fixture controls are distinct.
 * Capture advances one stock phase per tick. A completed write increments
 * the shot counter even if the operator continues pressing JUMP or SET. */
int sim_command(Sim *s, const char *cmd)
{
    bool expose = false;
    if (physical(cmd)) {
        stock_input(s, cmd);
        observe(s, cmd);
    } else if (!strcmp(cmd, "tick")) {
        if (s->capture == EXPOSE) s->capture = WRITE;
        else if (s->capture == WRITE) { s->capture = IDLE; ++s->shots; }
        else guest_step(s);
    } else if (!strcmp(cmd, "release")) {
        if (s->capture == HALF) s->capture = IDLE;
    } else if (!strcmp(cmd, "reference-off")) s->reference_loaded = false;
    else if (!strcmp(cmd, "reference-on")) s->reference_loaded = true;
    else if (!strcmp(cmd, "expose")) expose = true;
    else if (!strcmp(cmd, "revoke")) close_window(s);
    else if (!strcmp(cmd, "shutdown")) { s->shutdown = true; close_window(s); }
    else if (!strcmp(cmd, "lcd") || !strcmp(cmd, "hold")) {
        if (!strcmp(cmd, "lcd")) s->lcd_off = !s->lcd_off;
        else s->hold = !s->hold;
        close_window(s);
    } else return -1;
    return (int)ui_draw(&s->ui, grant(s), expose, s->scratch, accept_row, s);
}

const char *sim_display(const Sim *s)
{
    static const char *const names[] = {"Canon shooting", "Canon menu", "Canon playback"};
    if (s->shutdown) return "Shutdown";
    if (s->capture == EXPOSE) return "Exposing";
    if (s->capture == WRITE) return "Writing to card";
    if (s->capture == HALF) return "Shutter half-press";
    if (s->lcd_off) return "LCD off";
    if (s->hold) return "Canon hold";
    return grant(s) ? "Silver Lantern" : names[s->stock];
}
const uint8_t *sim_pixels(const Sim *s) { return s->display_bytes[0]; }
unsigned sim_commands(const Sim *s) { return s->commands; }
unsigned sim_jumps(const Sim *s) { return s->playback_jumps; }
unsigned sim_shots(const Sim *s) { return s->shots; }
bool sim_working(const Sim *s)
{
#ifdef SL_UI_RUNTIME
    if (s->developer && s->developer->link.job_id && s->capture == IDLE &&
        s->stock == SHOOT && !s->hold && !s->shutdown) return true;
#endif
    return s->ui.job == UI_WORKING;
}
