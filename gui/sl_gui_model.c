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

static sl_gui_help_t H(const char *what, const char *when, const char *affects,
                       const char *tradeoffs, const char *unavailable) {
    sl_gui_help_t h;
    h.what = what ? what : "";
    h.when = when ? when : "";
    h.affects = affects ? affects : "";
    h.tradeoffs = tradeoffs ? tradeoffs : "";
    h.unavailable = unavailable ? unavailable : "";
    return h;
}

static sl_gui_item_t make_choice(const char *key, const char *label, int value_index,
                                 const char *const *options, int cap, const char *cap_note,
                                 const char *desc, sl_gui_help_t help) {
    sl_gui_item_t it;
    memset(&it, 0, sizeof(it));
    it.key = key; it.label = label; it.kind = SL_GUI_ITEM_CHOICE;
    it.value_index = value_index;
    it.options = options; it.option_count = opt_count(options);
    it.capability = cap; it.capability_note = cap_note ? cap_note : "";
    it.description = desc; it.help = help; it.host_only = 1;
    return it;
}

static sl_gui_item_t make_toggle(const char *key, const char *label, int on,
                                 int cap, const char *cap_note,
                                 const char *desc, sl_gui_help_t help) {
    sl_gui_item_t it;
    memset(&it, 0, sizeof(it));
    it.key = key; it.label = label; it.kind = SL_GUI_ITEM_TOGGLE;
    it.value_index = on ? 1 : 0;
    it.capability = cap; it.capability_note = cap_note ? cap_note : "";
    it.description = desc; it.help = help; it.host_only = 1;
    return it;
}

static sl_gui_item_t make_info(const char *key, const char *label, const char *const *value_slot,
                               const char *desc, sl_gui_help_t help) {
    sl_gui_item_t it;
    memset(&it, 0, sizeof(it));
    it.key = key; it.label = label; it.kind = SL_GUI_ITEM_INFO;
    it.options = value_slot; it.option_count = value_slot ? 1 : 0;
    it.capability = -1; it.capability_note = "";
    it.description = desc; it.help = help; it.host_only = 1;
    return it;
}

static sl_gui_item_t make_action(const char *key, const char *label, const char *desc, sl_gui_help_t help) {
    sl_gui_item_t it;
    memset(&it, 0, sizeof(it));
    it.key = key; it.label = label; it.kind = SL_GUI_ITEM_ACTION;
    it.options = INFO_ABOUT; it.option_count = 1; /* display "Open" like Python */
    it.capability = -1; it.capability_note = "";
    it.description = desc; it.help = help; it.host_only = 1;
    return it;
}

/* ---- init ---- */
void sl_gui_init(sl_gui_app_t *app) {
    sl_gui_tile_screen_t *sc;
    const char *fusion_na = "Fusion unavailable: planned objective, not implemented";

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

    /* Emulsion */
    sc = &app->screens[0];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "emulsion"; sc->title = "Emulsion"; sc->item_count = 5;
    sc->items[0] = make_choice("profile","Profile",0,OPT_PROFILES,-1,"","Film-inspired profile",
        H("Selects a film-inspired color and tone profile.",
          "Use when you want a specific film look as a starting point.",
          "Color response, contrast, and tonal rendering in the preview/develop path.",
          "Stronger looks can reduce neutrality. Profiles are host previews; camera pipeline is not connected.",""));
    sc->items[1] = make_choice("grain","Film Grain",2,OPT_GRAIN,-1,"","Grain rendering amount",
        H("Controls the amount of Film Grain added by the look.",
          "Use for a textured film aesthetic or to mask minor noise.",
          "Visible texture, especially in midtones and shadows.",
          "More grain reduces fine detail clarity. Off keeps the cleanest image.",""));
    sc->items[2] = make_toggle("halation","Halation",0,-1,"","Red glow near highlights",
        H("Halation simulates a soft reddish glow around bright highlights.",
          "Use for cinematic highlight character in high-contrast scenes.",
          "Bright edges and highlights gain a warm halo effect.",
          "Can reduce edge clarity and look unnatural if overused.",""));
    sc->items[3] = make_toggle("bloom","Highlight Bloom",0,-1,"","Soft highlight spread",
        H("Highlight Bloom softly spreads bright highlights into nearby areas.",
          "Use for gentle highlight rolloff or a dreamy bright look.",
          "Highlight transitions become softer and less harsh.",
          "Too much bloom lowers perceived sharpness and can hide detail.",""));
    sc->items[4] = make_choice("push_pull","Push/Pull",2,OPT_PUSH_PULL,-1,"","Development push/pull",
        H("Push/Pull simulates developing film brighter (push) or darker (pull).",
          "Use push for underexposed scenes; pull for bright scenes or softer contrast.",
          "Overall brightness, contrast, and grain/tonal character.",
          "Pushing increases contrast and noise/grain appearance; pulling can flatten highlights.",""));

    /* Fusion */
    sc = &app->screens[1];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "fusion"; sc->title = "Fusion"; sc->item_count = 5;
    sc->items[0] = make_choice("fusion_mode","Mode",0,OPT_FUSION_MODE,SL_GUI_CAP_FUSION,fusion_na,"Multi-frame fusion output",
        H("Selects the Fusion output mode for multi-frame capture.",
          "Use when combining multiple frames for cleaner or higher-detail output.",
          "Output size, capture workflow, and processing requirements.",
          "More frames need steadier capture and more processing. Unavailable until implemented.",fusion_na));
    sc->items[1] = make_toggle("super_resolution","Super Resolution",0,SL_GUI_CAP_FUSION,fusion_na,"Detail enhancement mode",
        H("Super Resolution combines frames to recover finer detail than a single frame.",
          "Use on static subjects with careful alignment for extra detail.",
          "Detail rendering, processing cost, and artifact risk.",
          "Motion or misalignment can cause artifacts. Unavailable until implemented.",fusion_na));
    sc->items[2] = make_choice("alignment","Frame Alignment",0,OPT_ALIGNMENT,SL_GUI_CAP_FUSION,fusion_na,"Frame alignment mode",
        H("Frame Alignment compensates for movement between frames before merging.",
          "Use Stationary for tripod shots; Aligned for small hand movement.",
          "Merge sharpness and ghosting/artifact behavior.",
          "Alignment can fail on complex motion. Unavailable until implemented.",fusion_na));
    sc->items[3] = make_choice("capture_count","Frames",0,OPT_FRAMES_248,SL_GUI_CAP_FUSION,fusion_na,"Captured frames for fusion",
        H("Sets how many frames Fusion captures and combines.",
          "Use more frames for noise reduction; fewer for speed and less motion risk.",
          "Capture time, memory/processing load, and merge quality.",
          "More frames increase motion blur/ghost risk. Unavailable until implemented.",fusion_na));
    sc->items[4] = make_info("status","Status",INFO_FUSION_STATUS,"Roadmap status",
        H("Reports the current implementation status of Fusion.",
          "Check before expecting multi-frame features to work.",
          "No camera behavior; informational only.",
          "Fusion is a planned objective, not an implemented camera feature.",fusion_na));

    /* Exposure */
    sc = &app->screens[2];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "exposure"; sc->title = "Exposure"; sc->item_count = 4;
    sc->items[0] = make_choice("ev_comp","EV Comp",3,OPT_EV,-1,"","Exposure compensation",
        H("EV Comp biases exposure brighter (+) or darker (-).",
          "Use +EV for dark subjects/backlight; -EV to protect highlights.",
          "Overall image brightness and highlight/shadow clipping risk.",
          "Too much +EV clips highlights; too much -EV deepens shadow noise. Host-only setting.",""));
    sc->items[1] = make_choice("metering","Metering",0,OPT_METERING,-1,"","Metering display mode",
        H("Metering selects how the scene is evaluated for exposure.",
          "Evaluative for general scenes; Partial/Spot for difficult light.",
          "Which scene areas influence exposure decisions.",
          "Spot can miss overall balance; Evaluative can be fooled by strong backlight. Host-only setting.",""));
    sc->items[2] = make_toggle("highlight_tone","Highlight Tone",0,-1,"","Preserve bright highlights",
        H("Highlight Tone prioritizes preserving detail in bright areas.",
          "Use in high-contrast scenes with important highlights.",
          "Highlight rolloff and clipping behavior.",
          "May darken midtones slightly. Host-only setting; no camera control connected.",""));
    sc->items[3] = make_toggle("zebra","Zebras",0,-1,"","Clipping warning overlay",
        H("Zebras overlay stripes on areas near or at clipping.",
          "Use when setting exposure to avoid losing highlight detail.",
          "A warning overlay only; it does not change image pixels.",
          "Zebras indicate risk, not final output. Host-only preview aid.",""));

    /* Low Light */
    sc = &app->screens[3];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "low_light"; sc->title = "Low Light"; sc->item_count = 4;
    sc->items[0] = make_choice("nr_strength","NR Strength",2,OPT_NR,-1,"","Noise reduction strength",
        H("NR Strength controls how aggressively noise is reduced.",
          "Use higher values in dark, high-ISO scenes.",
          "Luminance noise, fine detail, and texture.",
          "Higher NR can smear detail and look waxy. Low/Off preserves texture.",""));
    sc->items[1] = make_toggle("chroma_nr","Chroma NR",1,-1,"","Color noise reduction",
        H("Chroma NR reduces color speckles while keeping luminance detail.",
          "Use in low light where color blotches appear in shadows.",
          "Color noise in shadows and midtones.",
          "Too much can dull subtle color. Usually safer than strong luminance NR.",""));
    sc->items[2] = make_toggle("hot_pixel","Hot Pixel",1,-1,"","Hot-pixel removal",
        H("Hot Pixel removal detects and replaces bright stuck pixels.",
          "Use for long exposures or high ISO where hot pixels appear.",
          "Isolated bright pixel artifacts.",
          "Overly aggressive removal can affect tiny star-like details. Host-only setting.",""));
    sc->items[3] = make_choice("multi_frame","Multi-Frame Merge",0,OPT_MERGE,-1,"","Multi-frame noise merge",
        H("Multi-Frame Merge combines multiple exposures to reduce noise.",
          "Use on static scenes or with alignment for cleaner low-light images.",
          "Noise level, detail retention, and capture time.",
          "More frames reduce noise but increase motion/ghost risk and processing. Host-only setting.",""));

    /* Develop */
    sc = &app->screens[4];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "develop"; sc->title = "Develop"; sc->item_count = 4;
    sc->items[0] = make_choice("white_balance","White Balance",0,OPT_WB,-1,"","White balance preset",
        H("White Balance sets the neutral color temperature/tint reference.",
          "Match the light source, or choose creatively for mood.",
          "Overall color cast and neutral tones.",
          "Wrong WB causes blue/orange or green/magenta casts. Custom needs careful tuning. Host-only.",""));
    sc->items[1] = make_choice("contrast","Contrast",2,OPT_CONTRAST,-1,"","Contrast adjustment",
        H("Contrast adjusts separation between dark and bright tones.",
          "Increase for punch; decrease for flat/log-like or soft scenes.",
          "Tonal separation, shadow depth, and highlight intensity.",
          "High contrast can clip shadows/highlights; low contrast can look dull.",""));
    sc->items[2] = make_choice("saturation","Saturation",2,OPT_SAT,-1,"","Saturation adjustment",
        H("Saturation controls color intensity.",
          "Increase for vivid color; decrease for muted or neutral looks.",
          "Color vividness across the image.",
          "Too high causes unnatural skin tones and clipping; too low can look washed out.",""));
    sc->items[3] = make_choice("tone_curve","Tone Curve",0,OPT_TONE,-1,"","Tone curve selection",
        H("Tone Curve shapes how shadows, midtones, and highlights map.",
          "Standard for normal use; Soft for portraits; Hard for punch; Filmic for rolloff.",
          "Contrast shape, highlight rolloff, and shadow response.",
          "Aggressive curves can clip or crush detail. Filmic may reduce midtone contrast.",""));

    /* System */
    sc = &app->screens[5];
    memset(sc, 0, sizeof(*sc));
    sc->tile_id = "system"; sc->title = "System"; sc->item_count = 6;
    sc->items[0] = make_info("version","Version",INFO_VERSION,"Silver Lantern version",
        H("Shows the current Silver Lantern software version.",
          "Check when reporting issues or comparing builds.",
          "Informational only; no image settings change.",
          "Host simulator build identifier; not camera firmware version.",""));
    sc->items[1] = make_info("display","Display",INFO_DISPLAY,"Simulator display target",
        H("Shows the logical display size used by the UI.",
          "Use to confirm layout targets the EOS 30D LCD constraints.",
          "Informational only; rendering is fixed to this logical size.",
          "This is a host simulator target, not a claim of camera framebuffer access.",""));
    sc->items[2] = make_info("live_view_cap","Live View",INFO_LV_CAP,"Capability status",
        H("Reports whether genuine sensor Live View is available.",
          "Check before expecting live sensor preview.",
          "No behavior unless hardware capability becomes verified and implemented.",
          "Unavailable on EOS 30D until genuine sensor Live View is supported with evidence.",
          "Unavailable until genuine sensor Live View is supported"));
    sc->items[3] = make_info("fusion_cap","Fusion",INFO_FUSION_CAP,"Capability status",
        H("Reports whether Fusion multi-frame features are available.",
          "Check before planning multi-frame workflows.",
          "No behavior; gated Fusion controls remain unavailable.",
          "Fusion is a planned objective, not implemented in this build.",fusion_na));
    sc->items[4] = make_info("host_mode","Host Only",INFO_HOST,"No camera controls connected",
        H("Indicates settings are host-simulator state, not camera controls.",
          "Read this to avoid assuming camera behavior from UI changes.",
          "Prevents over-claiming: UI changes do not drive camera hardware.",
          "Camera connectivity, storage, and sensor paths are not connected in this simulator.",""));
    sc->items[5] = make_action("about","About","Project information",
        H("Shows project information for Silver Lantern.",
          "Use to confirm this is the host GUI simulator.",
          "Displays a status message; no files or hardware are touched.",
          "Host-only simulator. No camera payloads, no sensor simulation.",""));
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
