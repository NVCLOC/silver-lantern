/* sl_gui_model.c - Deterministic GUI state model for Silver Lantern.
 *
 * Portable C port of simulator/model.py. No heap allocation.
 * Logical input events follow AGENTS.md hardware model.
 */
#include "sl_gui.h"

#include <stdio.h>
#include <string.h>

static void set_status(sl_gui_app_t *app, const char *msg) {
    if (!msg) msg = "";
    snprintf(app->status, sizeof(app->status), "%s", msg);
}

static int clamp_int(int v, int lo, int hi) {
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* ---- static option lists ---- */
static const char *const OPT_PROFILES[] = {
    "Provia 100F","Velvia 50","Portra 160","Portra 400","Ektar 100",
    "Gold 200","Superia 400","UltraMax 400","CineStill 800T","HP5 Plus",
    "Tri-X 400","Delta 3200","T-Max 3200", NULL
};
static const char *const OPT_GRAIN[] = {"Off","Low","Medium","High", NULL};
static const char *const OPT_PUSH_PULL[] = {"-2 EV","-1 EV","0 EV","+1 EV","+2 EV", NULL};
static const char *const OPT_FUSION_MODE[] = {"Off","12 MP","24 MP", NULL};
static const char *const OPT_ALIGNMENT[] = {"Off","Stationary","Aligned", NULL};
static const char *const OPT_FRAMES_248[] = {"2","4","8", NULL};
static const char *const OPT_EV[] = {"-2.0","-1.0","-0.5","0.0","+0.5","+1.0","+2.0", NULL};
static const char *const OPT_METERING[] = {"Evaluative","Partial","Spot", NULL};
static const char *const OPT_NR[] = {"Off","Low","Medium","High", NULL};
static const char *const OPT_MERGE[] = {"Off","2 frames","4 frames","8 frames","16 frames", NULL};
static const char *const OPT_WB[] = {"Daylight","Cloudy","Shade","Tungsten","Fluorescent","Custom", NULL};
static const char *const OPT_CONTRAST[] = {"-2","-1","0","+1","+2", NULL};
static const char *const OPT_SAT[] = {"-2","-1","0","+1","+2", NULL};
static const char *const OPT_TONE[] = {"Standard","Soft","Hard","Filmic", NULL};

/* INFO value slots (stable pointers) */
static const char *const INFO_VERSION[] = {"0.1.0-dev", NULL};
static const char *const INFO_DISPLAY[] = {"320x240 logical", NULL};
static const char *const INFO_LV_CAP[] = {"Unavailable", NULL};
static const char *const INFO_FUSION_CAP[] = {"Unavailable", NULL};
static const char *const INFO_HOST[] = {"Simulator", NULL};
static const char *const INFO_ABOUT[] = {"Open", NULL};
static const char *const INFO_FUSION_STATUS[] = {"Planned only", NULL};

static int opt_count(const char *const *opts) {
    int n = 0;
    if (!opts) return 0;
    while (opts[n]) n++;
    return n;
}

static int opt_index(const char *const *opts, int count, int value_index) {
    (void)opts;
    if (count <= 0) return 0;
    if (value_index < 0) return 0;
    if (value_index >= count) return count - 1;
    return value_index;
}

/* ---- item helpers ---- */
int sl_gui_item_is_available(const sl_gui_app_t *app, const sl_gui_item_t *item) {
    if (!item) return 0;
    if (item->capability < 0) return 1;
    if (item->capability >= SL_GUI_CAP_COUNT) return 0;
    return app->capabilities[item->capability] ? 1 : 0;
}

const char *sl_gui_item_unavailable_reason(const sl_gui_app_t *app, const sl_gui_item_t *item) {
    if (!item) return "Unavailable";
    if (sl_gui_item_is_available(app, item)) return "";
    if (item->capability_note && item->capability_note[0]) return item->capability_note;
    if (item->help.unavailable && item->help.unavailable[0]) return item->help.unavailable;
    return "Capability unavailable";
}

char *sl_gui_item_display_value(const sl_gui_app_t *app, const sl_gui_item_t *item,
                                char *buf, size_t buf_size) {
    if (!buf || buf_size == 0) return buf;
    buf[0] = '\0';
    if (!item) return buf;
    if (!sl_gui_item_is_available(app, item)) {
        snprintf(buf, buf_size, "%s", "Unavailable");
        return buf;
    }
    switch (item->kind) {
    case SL_GUI_ITEM_TOGGLE:
        snprintf(buf, buf_size, "%s", item->value_index ? "On" : "Off");
        break;
    case SL_GUI_ITEM_ACTION:
        snprintf(buf, buf_size, "%s", "Run");
        break;
    case SL_GUI_ITEM_INFO:
        if (item->options && item->option_count > 0 && item->options[0])
            snprintf(buf, buf_size, "%s", item->options[0]);
        else
            snprintf(buf, buf_size, "%s", "");
        break;
    case SL_GUI_ITEM_CHOICE:
    default:
        if (item->options && item->option_count > 0) {
            int idx = opt_index(item->options, item->option_count, item->value_index);
            snprintf(buf, buf_size, "%s", item->options[idx] ? item->options[idx] : "");
        } else {
            snprintf(buf, buf_size, "%s", "");
        }
        break;
    }
    return buf;
}

/* ---- screen helpers ---- */
static void screen_clamp(sl_gui_tile_screen_t *sc) {
    int max_visible = SL_GUI_VISIBLE_SETTINGS;
    int max_scroll;
    if (!sc || sc->item_count <= 0) {
        if (sc) { sc->selected = 0; sc->scroll = 0; }
        return;
    }
    sc->selected = clamp_int(sc->selected, 0, sc->item_count - 1);
    if (sc->selected < sc->scroll) sc->scroll = sc->selected;
    if (sc->selected >= sc->scroll + max_visible) sc->scroll = sc->selected - max_visible + 1;
    max_scroll = sc->item_count - max_visible;
    if (max_scroll < 0) max_scroll = 0;
    sc->scroll = clamp_int(sc->scroll, 0, max_scroll);
}

/* Immutable item definition separated from mutable app state. */
typedef struct {
    const char *key;
    const char *label;
    sl_gui_item_kind_t kind;
    int default_value;
    const char *const *options;
    int capability;
    const char *capability_note;
    const char *description;
    sl_gui_help_t help;
    int host_only;
} sl_gui_item_def_t;

#define H(w,wn,a,t,u) {(w),(wn),(a),(t),(u)}

static const sl_gui_item_def_t EMULSION_DEFS[] = {
    {"profile","Profile",SL_GUI_ITEM_CHOICE,0,OPT_PROFILES,-1,"","Film-inspired profile",
     H("Selects a film-inspired color and tone profile.",
       "Use when you want a specific film look as a starting point.",
       "Color response, contrast, and tonal rendering in the preview/develop path.",
       "Stronger looks can reduce neutrality. Profiles are host previews; camera pipeline is not connected.",""),1},
    {"grain","Film Grain",SL_GUI_ITEM_CHOICE,2,OPT_GRAIN,-1,"","Grain rendering amount",
     H("Controls the amount of Film Grain added by the look.",
       "Use for a textured film aesthetic or to mask minor noise.",
       "Visible texture, especially in midtones and shadows.",
       "More grain reduces fine detail clarity. Off keeps the cleanest image.",""),1},
    {"halation","Halation",SL_GUI_ITEM_TOGGLE,0,NULL,-1,"","Red glow near highlights",
     H("Halation simulates a soft reddish glow around bright highlights.",
       "Use for cinematic highlight character in high-contrast scenes.",
       "Bright edges and highlights gain a warm halo effect.",
       "Can reduce edge clarity and look unnatural if overused.",""),1},
    {"bloom","Highlight Bloom",SL_GUI_ITEM_TOGGLE,0,NULL,-1,"","Soft highlight spread",
     H("Highlight Bloom softly spreads bright highlights into nearby areas.",
       "Use for gentle highlight rolloff or a dreamy bright look.",
       "Highlight transitions become softer and less harsh.",
       "Too much bloom lowers perceived sharpness and can hide detail.",""),1},
    {"push_pull","Push/Pull",SL_GUI_ITEM_CHOICE,2,OPT_PUSH_PULL,-1,"","Development push/pull",
     H("Push/Pull simulates developing film brighter (push) or darker (pull).",
       "Use push for underexposed scenes; pull for bright scenes or softer contrast.",
       "Overall brightness, contrast, and grain/tonal character.",
       "Pushing increases contrast and noise/grain appearance; pulling can flatten highlights.",""),1},
};

static const sl_gui_item_def_t FUSION_DEFS[] = {
    {"fusion_mode","Mode",SL_GUI_ITEM_CHOICE,0,OPT_FUSION_MODE,SL_GUI_CAP_FUSION,
     "Fusion unavailable: planned objective, not implemented","Multi-frame fusion output",
     H("Selects the Fusion output mode for multi-frame capture.",
       "Use when combining multiple frames for cleaner or higher-detail output.",
       "Output size, capture workflow, and processing requirements.",
       "More frames need steadier capture and more processing. Unavailable until implemented.",
       "Fusion unavailable: planned objective, not implemented"),1},
    {"super_resolution","Super Resolution",SL_GUI_ITEM_TOGGLE,0,NULL,SL_GUI_CAP_FUSION,
     "Fusion unavailable: planned objective, not implemented","Detail enhancement mode",
     H("Super Resolution combines frames to recover finer detail than a single frame.",
       "Use on static subjects with careful alignment for extra detail.",
       "Detail rendering, processing cost, and artifact risk.",
       "Motion or misalignment can cause artifacts. Unavailable until implemented.",
       "Fusion unavailable: planned objective, not implemented"),1},
    {"alignment","Frame Alignment",SL_GUI_ITEM_CHOICE,0,OPT_ALIGNMENT,SL_GUI_CAP_FUSION,
     "Fusion unavailable: planned objective, not implemented","Frame alignment mode",
     H("Frame Alignment compensates for movement between frames before merging.",
       "Use Stationary for tripod shots; Aligned for small hand movement.",
       "Merge sharpness and ghosting/artifact behavior.",
       "Alignment can fail on complex motion. Unavailable until implemented.",
       "Fusion unavailable: planned objective, not implemented"),1},
    {"capture_count","Frames",SL_GUI_ITEM_CHOICE,0,OPT_FRAMES_248,SL_GUI_CAP_FUSION,
     "Fusion unavailable: planned objective, not implemented","Captured frames for fusion",
     H("Sets how many frames Fusion captures and combines.",
       "Use more frames for noise reduction; fewer for speed and less motion risk.",
       "Capture time, memory/processing load, and merge quality.",
       "More frames increase motion blur/ghost risk. Unavailable until implemented.",
       "Fusion unavailable: planned objective, not implemented"),1},
    {"status","Status",SL_GUI_ITEM_INFO,0,INFO_FUSION_STATUS,-1,"","Roadmap status",
     H("Reports the current implementation status of Fusion.",
       "Check before expecting multi-frame features to work.",
       "No camera behavior; informational only.",
       "Fusion is a planned objective, not an implemented camera feature.",
       "Fusion unavailable: planned objective, not implemented"),1},
};

static const sl_gui_item_def_t EXPOSURE_DEFS[] = {
    {"ev_comp","EV Comp",SL_GUI_ITEM_CHOICE,3,OPT_EV,-1,"","Exposure compensation",
     H("EV Comp biases exposure brighter (+) or darker (-).",
       "Use +EV for dark subjects/backlight; -EV to protect highlights.",
       "Overall image brightness and highlight/shadow clipping risk.",
       "Too much +EV clips highlights; too much -EV deepens shadow noise. Host-only setting.",""),1},
    {"metering","Metering",SL_GUI_ITEM_CHOICE,0,OPT_METERING,-1,"","Metering display mode",
     H("Metering selects how the scene is evaluated for exposure.",
       "Evaluative for general scenes; Partial/Spot for difficult light.",
       "Which scene areas influence exposure decisions.",
       "Spot can miss overall balance; Evaluative can be fooled by strong backlight. Host-only setting.",""),1},
    {"highlight_tone","Highlight Tone",SL_GUI_ITEM_TOGGLE,0,NULL,-1,"","Preserve bright highlights",
     H("Highlight Tone prioritizes preserving detail in bright areas.",
       "Use in high-contrast scenes with important highlights.",
       "Highlight rolloff and clipping behavior.",
       "May darken midtones slightly. Host-only setting; no camera control connected.",""),1},
    {"zebra","Zebras",SL_GUI_ITEM_TOGGLE,0,NULL,-1,"","Clipping warning overlay",
     H("Zebras overlay stripes on areas near or at clipping.",
       "Use when setting exposure to avoid losing highlight detail.",
       "A warning overlay only; it does not change image pixels.",
       "Zebras indicate risk, not final output. Host-only preview aid.",""),1},
};

static const sl_gui_item_def_t LOW_LIGHT_DEFS[] = {
    {"nr_strength","NR Strength",SL_GUI_ITEM_CHOICE,2,OPT_NR,-1,"","Noise reduction strength",
     H("NR Strength controls how aggressively noise is reduced.",
       "Use higher values in dark, high-ISO scenes.",
       "Luminance noise, fine detail, and texture.",
       "Higher NR can smear detail and look waxy. Low/Off preserves texture.",""),1},
    {"chroma_nr","Chroma NR",SL_GUI_ITEM_TOGGLE,1,NULL,-1,"","Color noise reduction",
     H("Chroma NR reduces color speckles while keeping luminance detail.",
       "Use in low light where color blotches appear in shadows.",
       "Color noise in shadows and midtones.",
       "Too much can dull subtle color. Usually safer than strong luminance NR.",""),1},
    {"hot_pixel","Hot Pixel",SL_GUI_ITEM_TOGGLE,1,NULL,-1,"","Hot-pixel removal",
     H("Hot Pixel removal detects and replaces bright stuck pixels.",
       "Use for long exposures or high ISO where hot pixels appear.",
       "Isolated bright pixel artifacts.",
       "Overly aggressive removal can affect tiny star-like details. Host-only setting.",""),1},
    {"multi_frame","Multi-Frame Merge",SL_GUI_ITEM_CHOICE,0,OPT_MERGE,-1,"","Multi-frame noise merge",
     H("Multi-Frame Merge combines multiple exposures to reduce noise.",
       "Use on static scenes or with alignment for cleaner low-light images.",
       "Noise level, detail retention, and capture time.",
       "More frames reduce noise but increase motion/ghost risk and processing. Host-only setting.",""),1},
};

static const sl_gui_item_def_t DEVELOP_DEFS[] = {
    {"white_balance","White Balance",SL_GUI_ITEM_CHOICE,0,OPT_WB,-1,"","White balance preset",
     H("White Balance sets the neutral color temperature/tint reference.",
       "Match the light source, or choose creatively for mood.",
       "Overall color cast and neutral tones.",
       "Wrong WB causes blue/orange or green/magenta casts. Custom needs careful tuning. Host-only.",""),1},
    {"contrast","Contrast",SL_GUI_ITEM_CHOICE,2,OPT_CONTRAST,-1,"","Contrast adjustment",
     H("Contrast adjusts separation between dark and bright tones.",
       "Increase for punch; decrease for flat/log-like or soft scenes.",
       "Tonal separation, shadow depth, and highlight intensity.",
       "High contrast can clip shadows/highlights; low contrast can look dull.",""),1},
    {"saturation","Saturation",SL_GUI_ITEM_CHOICE,2,OPT_SAT,-1,"","Saturation adjustment",
     H("Saturation controls color intensity.",
       "Increase for vivid color; decrease for muted or neutral looks.",
       "Color vividness across the image.",
       "Too high causes unnatural skin tones and clipping; too low can look washed out.",""),1},
    {"tone_curve","Tone Curve",SL_GUI_ITEM_CHOICE,0,OPT_TONE,-1,"","Tone curve selection",
     H("Tone Curve shapes how shadows, midtones, and highlights map.",
       "Standard for normal use; Soft for portraits; Hard for punch; Filmic for rolloff.",
       "Contrast shape, highlight rolloff, and shadow response.",
       "Aggressive curves can clip or crush detail. Filmic may reduce midtone contrast.",""),1},
};

static const sl_gui_item_def_t SYSTEM_DEFS[] = {
    {"version","Version",SL_GUI_ITEM_INFO,0,INFO_VERSION,-1,"","Silver Lantern version",
     H("Shows the current Silver Lantern software version.",
       "Check when reporting issues or comparing builds.",
       "Informational only; no image settings change.",
       "Host simulator build identifier; not camera firmware version.",""),1},
    {"display","Display",SL_GUI_ITEM_INFO,0,INFO_DISPLAY,-1,"","Simulator display target",
     H("Shows the logical display size used by the UI.",
       "Use to confirm layout targets the EOS 30D LCD constraints.",
       "Informational only; rendering is fixed to this logical size.",
       "This is a host simulator target, not a claim of camera framebuffer access.",""),1},
    {"live_view_cap","Live View",SL_GUI_ITEM_INFO,0,INFO_LV_CAP,-1,"","Capability status",
     H("Reports whether genuine sensor Live View is available.",
       "Check before expecting live sensor preview.",
       "No behavior unless hardware capability becomes verified and implemented.",
       "Unavailable on EOS 30D until genuine sensor Live View is supported with evidence.",
       "Unavailable until genuine sensor Live View is supported"),1},
    {"fusion_cap","Fusion",SL_GUI_ITEM_INFO,0,INFO_FUSION_CAP,-1,"","Capability status",
     H("Reports whether Fusion multi-frame features are available.",
       "Check before planning multi-frame workflows.",
       "No behavior; gated Fusion controls remain unavailable.",
       "Fusion is a planned objective, not implemented in this build.",
       "Fusion unavailable: planned objective, not implemented"),1},
    {"host_mode","Host Only",SL_GUI_ITEM_INFO,0,INFO_HOST,-1,"","No camera controls connected",
     H("Indicates settings are host-simulator state, not camera controls.",
       "Read this to avoid assuming camera behavior from UI changes.",
       "Prevents over-claiming: UI changes do not drive camera hardware.",
       "Camera connectivity, storage, and sensor paths are not connected in this simulator.",""),1},
    {"about","About",SL_GUI_ITEM_ACTION,0,INFO_ABOUT,-1,"","Project information",
     H("Shows project information for Silver Lantern.",
       "Use to confirm this is the host GUI simulator.",
       "Displays a status message; no files or hardware are touched.",
       "Host-only simulator. No camera payloads, no sensor simulation.",""),1},
};

static const struct { const char *id; const char *title; const sl_gui_item_def_t *defs; int count; } SCREEN_DEFS[] = {
    {"emulsion", "Emulsion", EMULSION_DEFS, 5},
    {"fusion",   "Fusion",   FUSION_DEFS,   5},
    {"exposure", "Exposure", EXPOSURE_DEFS, 4},
    {"low_light","Low Light",LOW_LIGHT_DEFS,4},
    {"develop",  "Develop",  DEVELOP_DEFS,  4},
    {"system",   "System",   SYSTEM_DEFS,   6},
};

#undef H

static void init_item(sl_gui_item_t *it, const sl_gui_item_def_t *d) {
    memset(it, 0, sizeof(*it));
    it->key = d->key;
    it->label = d->label;
    it->kind = d->kind;
    it->value_index = d->default_value;
    it->options = d->options;
    it->option_count = opt_count(d->options);
    it->capability = d->capability;
    it->capability_note = d->capability_note ? d->capability_note : "";
    it->description = d->description;
    it->help = d->help;
    it->host_only = d->host_only;
}

/* ---- init ---- */
void sl_gui_init(sl_gui_app_t *app) {
    int s, i;
    memset(app, 0, sizeof(*app));
    app->tile_count = 6;
    app->tiles[0] = (sl_gui_tile_t){"emulsion", "Emulsion", "Film looks & grain"};
    app->tiles[1] = (sl_gui_tile_t){"fusion",   "Fusion",   "Multi-frame merge"};
    app->tiles[2] = (sl_gui_tile_t){"exposure", "Exposure", "Tone and metering"};
    app->tiles[3] = (sl_gui_tile_t){"low_light","Low Light","Noise and merge"};
    app->tiles[4] = (sl_gui_tile_t){"develop",  "Develop",  "Color and tone"};
    app->tiles[5] = (sl_gui_tile_t){"system",   "System",   "Status and info"};

    app->screen = SL_GUI_SCREEN_HOME;
    app->home_index = 0;
    app->home_focus = 0;
    app->active_tile = -1;
    app->detail_key = -1;
    app->live_view.supported = 0;
    app->live_view.reason = "Unavailable until genuine sensor Live View is supported";
    app->capabilities[SL_GUI_CAP_LIVE_VIEW] = 0;
    app->capabilities[SL_GUI_CAP_FUSION] = 0;
    set_status(app, "Ready");

    for (s = 0; s < 6; s++) {
        sl_gui_tile_screen_t *sc = &app->screens[s];
        memset(sc, 0, sizeof(*sc));
        sc->tile_id = SCREEN_DEFS[s].id;
        sc->title = SCREEN_DEFS[s].title;
        sc->item_count = SCREEN_DEFS[s].count;
        for (i = 0; i < sc->item_count; i++) init_item(&sc->items[i], &SCREEN_DEFS[s].defs[i]);
    }
}

void sl_gui_reset_navigation(sl_gui_app_t *app) {
    int s;
    if (!app) return;
    app->screen = SL_GUI_SCREEN_HOME;
    app->home_index = 0;
    app->home_focus = 0;
    app->active_tile = -1;
    app->detail_key = -1;
    for (s = 0; s < app->tile_count && s < SL_GUI_MAX_TILES; s++) {
        app->screens[s].selected = 0;
        app->screens[s].scroll = 0;
    }
    set_status(app, "Home");
}

/* ---- queries ---- */
sl_gui_screen_t sl_gui_get_screen(const sl_gui_app_t *app) { return app ? app->screen : SL_GUI_SCREEN_HOME; }

int sl_gui_is_live_view_focused(const sl_gui_app_t *app) {
    return app && app->screen == SL_GUI_SCREEN_HOME && app->home_focus == app->tile_count;
}

const sl_gui_tile_screen_t *sl_gui_get_active_screen(const sl_gui_app_t *app) {
    if (!app || app->active_tile < 0 || app->active_tile >= app->tile_count) return NULL;
    return &app->screens[app->active_tile];
}
sl_gui_tile_screen_t *sl_gui_get_active_screen_mut(sl_gui_app_t *app) {
    if (!app || app->active_tile < 0 || app->active_tile >= app->tile_count) return NULL;
    return &app->screens[app->active_tile];
}

const sl_gui_item_t *sl_gui_get_detail_item(const sl_gui_app_t *app) {
    const sl_gui_tile_screen_t *sc;
    if (!app || app->screen != SL_GUI_SCREEN_DETAIL || app->detail_key < 0) return NULL;
    sc = sl_gui_get_active_screen(app);
    if (!sc || app->detail_key >= sc->item_count) return NULL;
    return &sc->items[app->detail_key];
}
sl_gui_item_t *sl_gui_get_detail_item_mut(sl_gui_app_t *app) {
    sl_gui_tile_screen_t *sc;
    if (!app || app->screen != SL_GUI_SCREEN_DETAIL || app->detail_key < 0) return NULL;
    sc = sl_gui_get_active_screen_mut(app);
    if (!sc || app->detail_key >= sc->item_count) return NULL;
    return &sc->items[app->detail_key];
}

const sl_gui_item_t *sl_gui_find_item(const sl_gui_app_t *app, const char *tile_id, const char *key) {
    int i, j;
    if (!app || !tile_id || !key) return NULL;
    for (i = 0; i < app->tile_count; i++) {
        const sl_gui_tile_screen_t *sc = &app->screens[i];
        if (!sc->tile_id || strcmp(sc->tile_id, tile_id) != 0) continue;
        for (j = 0; j < sc->item_count; j++) {
            if (sc->items[j].key && strcmp(sc->items[j].key, key) == 0) return &sc->items[j];
        }
    }
    return NULL;
}
sl_gui_item_t *sl_gui_find_item_mut(sl_gui_app_t *app, const char *tile_id, const char *key) {
    return (sl_gui_item_t *)sl_gui_find_item(app, tile_id, key);
}

static const char *item_activate(sl_gui_app_t *app, sl_gui_item_t *item) {
    char vbuf[64];
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    switch (item->kind) {
    case SL_GUI_ITEM_CHOICE:
        if (item->option_count > 0) {
            int idx = opt_index(item->options, item->option_count, item->value_index);
            item->value_index = (idx + 1) % item->option_count;
        }
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    case SL_GUI_ITEM_TOGGLE:
        item->value_index = item->value_index ? 0 : 1;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    case SL_GUI_ITEM_ACTION:
        if (item->key && strcmp(item->key, "about") == 0)
            set_status(app, "Silver Lantern host simulator");
        else
            set_status(app, item->label);
        return app->status;
    case SL_GUI_ITEM_INFO:
    default:
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
}

static const char *item_adjust(sl_gui_app_t *app, sl_gui_item_t *item, int direction) {
    char vbuf[64];
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    if (item->kind == SL_GUI_ITEM_CHOICE && item->option_count > 0) {
        int idx = opt_index(item->options, item->option_count, item->value_index);
        idx = idx + direction;
        while (idx < 0) idx += item->option_count;
        idx = idx % item->option_count;
        item->value_index = idx;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
    if (item->kind == SL_GUI_ITEM_TOGGLE) {
        item->value_index = item->value_index ? 0 : 1;
        sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
        snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        return app->status;
    }
    sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
    snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
    return app->status;
}

const char *sl_gui_activate_live_view(sl_gui_app_t *app) {
    if (!app) return "";
    if (!app->live_view.supported) {
        set_status(app, app->live_view.reason);
        return app->status;
    }
    set_status(app, "Live View");
    return app->status;
}

static const char *handle_home(sl_gui_app_t *app, sl_gui_event_t ev) {
    int count = app->tile_count + 1;
    if (ev == SL_GUI_UP) {
        app->home_focus = (app->home_focus - 1 + count) % count;
        if (app->home_focus < app->tile_count) app->home_index = app->home_focus;
        set_status(app, sl_gui_is_live_view_focused(app) ? "Live View unavailable" : app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_DOWN) {
        app->home_focus = (app->home_focus + 1) % count;
        if (app->home_focus < app->tile_count) app->home_index = app->home_focus;
        set_status(app, sl_gui_is_live_view_focused(app) ? "Live View unavailable" : app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_SET) {
        if (sl_gui_is_live_view_focused(app)) return sl_gui_activate_live_view(app);
        app->screen = SL_GUI_SCREEN_TILE;
        app->active_tile = app->home_index;
        screen_clamp(&app->screens[app->active_tile]);
        snprintf(app->status, sizeof(app->status), "%s settings", app->tiles[app->home_index].label);
    } else if (ev == SL_GUI_BACK) {
        set_status(app, "Home");
    }
    return app->status;
}

static const char *handle_tile(sl_gui_app_t *app, sl_gui_event_t ev) {
    sl_gui_tile_screen_t *sc = sl_gui_get_active_screen_mut(app);
    if (!sc) {
        app->screen = SL_GUI_SCREEN_HOME; app->active_tile = -1;
        set_status(app, "Home"); return app->status;
    }
    if (ev == SL_GUI_BACK) {
        app->screen = SL_GUI_SCREEN_HOME; app->active_tile = -1;
        set_status(app, "Home"); return app->status;
    }
    if (sc->item_count <= 0) { set_status(app, "No settings"); return app->status; }
    if (ev == SL_GUI_UP) {
        sc->selected = (sc->selected - 1 + sc->item_count) % sc->item_count;
        screen_clamp(sc);
        set_status(app, sc->items[sc->selected].label);
    } else if (ev == SL_GUI_DOWN) {
        sc->selected = (sc->selected + 1) % sc->item_count;
        screen_clamp(sc);
        set_status(app, sc->items[sc->selected].label);
    } else if (ev == SL_GUI_SET) {
        sl_gui_item_t *item = &sc->items[sc->selected];
        char vbuf[64];
        app->screen = SL_GUI_SCREEN_DETAIL;
        app->detail_key = sc->selected;
        if (sl_gui_item_is_available(app, item)) {
            sl_gui_item_display_value(app, item, vbuf, sizeof(vbuf));
            snprintf(app->status, sizeof(app->status), "%s: %s", item->label, vbuf);
        } else {
            set_status(app, sl_gui_item_unavailable_reason(app, item));
        }
        screen_clamp(sc);
    }
    return app->status;
}

static const char *handle_detail(sl_gui_app_t *app, sl_gui_event_t ev) {
    sl_gui_tile_screen_t *sc = sl_gui_get_active_screen_mut(app);
    sl_gui_item_t *item = sl_gui_get_detail_item_mut(app);
    if (!sc || !item) {
        app->screen = sc ? SL_GUI_SCREEN_TILE : SL_GUI_SCREEN_HOME;
        app->detail_key = -1;
        set_status(app, "Back");
        return app->status;
    }
    if (ev == SL_GUI_BACK) {
        app->screen = SL_GUI_SCREEN_TILE;
        app->detail_key = -1;
        set_status(app, item->label);
        return app->status;
    }
    if (!sl_gui_item_is_available(app, item)) {
        set_status(app, sl_gui_item_unavailable_reason(app, item));
        return app->status;
    }
    if (ev == SL_GUI_UP) return item_adjust(app, item, -1);
    if (ev == SL_GUI_DOWN) return item_adjust(app, item, 1);
    if (ev == SL_GUI_SET) return item_activate(app, item);
    return app->status;
}

const char *sl_gui_handle_event(sl_gui_app_t *app, sl_gui_event_t ev) {
    if (!app) return "";
    if (ev != SL_GUI_UP && ev != SL_GUI_DOWN && ev != SL_GUI_SET && ev != SL_GUI_BACK) {
        snprintf(app->status, sizeof(app->status), "Ignored: %d", (int)ev);
        return app->status;
    }
    switch (app->screen) {
    case SL_GUI_SCREEN_HOME: return handle_home(app, ev);
    case SL_GUI_SCREEN_TILE: return handle_tile(app, ev);
    case SL_GUI_SCREEN_DETAIL: return handle_detail(app, ev);
    default: return app->status;
    }
}
