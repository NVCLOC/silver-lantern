"""State model and navigation for the Silver Lantern GUI simulator.

The model is deliberately portable and deterministic: it holds UI state only and
does not touch camera payloads, Canon firmware, or hardware.  Logical input
events follow the AGENTS.md hardware model: UP/DOWN are logical navigation
events mapped from physical controls, not physical buttons.
"""

from __future__ import annotations

from dataclasses import dataclass, field
from typing import List, Optional

# Logical navigation/input events.
UP = "UP"
DOWN = "DOWN"
SET = "SET"
BACK = "BACK"

# Capability names.  Unavailable capabilities must be reported as unavailable;
# the UI must not silently simulate them.
CAP_LIVE_VIEW = "live_view"
CAP_FUSION = "fusion"
CAP_CANON_EXPOSURE = "canon_exposure"  # Canon owns EV compensation and metering
CAP_LIVE_IMAGE = "live_image"  # zebras need a live image source
CAP_MULTI_FRAME = "multi_frame"  # no multi-frame capture source is connected

# Develop Contrast options, index 2 is neutral (matches gui/sl_gui_catalog.h).
CONTRAST_OPTIONS = ["-2", "-1", "0", "+1", "+2"]
TONE_STRIP_STEPS = 16


def tone_strip(contrast: str) -> List[int]:
    """Grey values of the 16-step reference after Contrast, pivoted on mid-gray.

    Mirrors ui_step() in gui/offline/ui.c: gain 2..6 over 4, truncated toward zero.
    """
    gain = 2 + CONTRAST_OPTIONS.index(contrast)
    out = []
    for step in range(TONE_STRIP_STEPS):
        ref = step * 255 // (TONE_STRIP_STEPS - 1)
        value = 128 + int((ref - 128) * gain / 4)
        out.append(max(0, min(255, value)))
    return out


@dataclass(frozen=True)
class LiveViewState:
    """Live View capability state.

    Genuine sensor Live View is not supported on the EOS 30D; the shortcut must
    remain visibly unavailable until that changes with hardware evidence.
    """

    supported: bool = False
    reason: str = "Unavailable until genuine sensor Live View is supported"

    @property
    def label(self) -> str:
        return "Live View" if self.supported else "Live View unavailable"


class ItemKind:
    CHOICE = "choice"
    TOGGLE = "toggle"
    ACTION = "action"
    INFO = "info"


@dataclass
class HelpContent:
    """Concise contextual help for a setting.

    All fields are short, plain-text strings sized for the 320x240 display.
    """

    what: str = ""
    when: str = ""
    affects: str = ""
    tradeoffs: str = ""
    unavailable: str = ""  # non-empty when feature is unavailable/gated


@dataclass
class SettingItem:
    """One setting/control row in a tile settings screen."""

    key: str
    label: str
    kind: str
    value: object = None
    options: List[object] = field(default_factory=list)
    capability: Optional[str] = None  # required capability; None = always available
    capability_note: str = ""
    description: str = ""
    help: HelpContent = field(default_factory=HelpContent)
    host_only: bool = True  # disconnected simulator setting unless proven otherwise

    def is_available(self, app: "GuiApp") -> bool:
        if self.capability is None:
            return True
        return app.capabilities.get(self.capability, False)

    def unavailable_reason(self, app: "GuiApp") -> str:
        if self.is_available(app):
            return ""
        if self.capability_note:
            return self.capability_note
        if self.help.unavailable:
            return self.help.unavailable
        return "Capability unavailable"

    @property
    def editable(self) -> bool:
        return self.kind in (ItemKind.CHOICE, ItemKind.TOGGLE)

    def shown_value(self, app: "GuiApp") -> object:
        """The uncommitted draft while this row is open for editing, else the saved value."""
        if (app.screen == Screen.DETAIL and app.detail_key == self.key
                and app.get_detail_item() is self):
            return app.draft
        return self.value

    def display_value(self, app: "GuiApp") -> str:
        if not self.is_available(app):
            return "Unavailable"
        value = self.shown_value(app)
        if self.kind == ItemKind.TOGGLE:
            return "On" if bool(value) else "Off"
        if self.kind == ItemKind.ACTION:
            return "Run"
        return str(value)

    def step(self, value: object, direction: int) -> object:
        """Next draft after one dial turn: +1 clockwise (DOWN), -1 counter-clockwise (UP)."""
        if self.kind == ItemKind.TOGGLE:
            return not bool(value)
        idx = self.options.index(value) if value in self.options else 0
        return self.options[(idx + direction) % len(self.options)]

    def perform_action(self, app: "GuiApp") -> str:
        if self.key == "about":
            return "Silver Lantern host simulator"
        if self.key == "tone_strip":
            return f"Tone strip at Contrast {app.get_setting('develop', 'contrast').value}"
        return f"{self.label}"


@dataclass
class TileScreen:
    """A settings screen for one main tile."""

    tile_id: str
    title: str
    items: List[SettingItem] = field(default_factory=list)
    selected: int = 0
    scroll: int = 0

    def clamp(self, max_visible: int = 5) -> None:
        if not self.items:
            self.selected = 0
            self.scroll = 0
            return
        self.selected = max(0, min(self.selected, len(self.items) - 1))
        if self.selected < self.scroll:
            self.scroll = self.selected
        if self.selected >= self.scroll + max_visible:
            self.scroll = self.selected - max_visible + 1
        max_scroll = max(0, len(self.items) - max_visible)
        self.scroll = max(0, min(self.scroll, max_scroll))

    def visible_items(self, max_visible: int = 5):
        self.clamp(max_visible)
        return list(
            enumerate(
                self.items[self.scroll : self.scroll + max_visible], start=self.scroll
            )
        )


@dataclass(frozen=True)
class Tile:
    id: str
    label: str
    description: str


class Screen:
    HOME = "home"
    TILE = "tile"
    DETAIL = "detail"


# Emulsion profiles are grounded in engine/profiles/*.film in this repo.
EMULSION_PROFILES = [
    "Provia 100F",
    "Velvia 50",
    "Portra 160",
    "Portra 400",
    "Ektar 100",
    "Gold 200",
    "Superia 400",
    "UltraMax 400",
    "CineStill 800T",
    "HP5 Plus",
    "Tri-X 400",
    "Delta 3200",
    "T-Max 3200",
]


def _h(what, when, affects, tradeoffs, unavailable=""):
    return HelpContent(
        what=what,
        when=when,
        affects=affects,
        tradeoffs=tradeoffs,
        unavailable=unavailable,
    )


class GuiApp:
    """Deterministic GUI state machine for the Silver Lantern host simulator."""

    WIDTH = 320
    HEIGHT = 240
    VISIBLE_SETTINGS = 5

    def __init__(self) -> None:
        self.tiles: List[Tile] = [
            Tile("emulsion", "Emulsion", "Film looks & grain"),
            Tile("fusion", "Fusion", "Multi-frame merge"),
            Tile("exposure", "Exposure", "Tone and metering"),
            Tile("low_light", "Low Light", "Noise and merge"),
            Tile("develop", "Develop", "Color and tone"),
            Tile("system", "System", "Status and info"),
        ]
        self.screen = Screen.HOME
        self.home_index = 0
        self.home_focus = 0  # 0..len(tiles)-1 = tile, len(tiles) = Live View shortcut
        self.active_tile: Optional[str] = None
        self.detail_key: Optional[str] = None
        self.draft: object = None  # uncommitted value of the open detail row
        self.live_view = LiveViewState(supported=False)
        self.capabilities = {
            CAP_LIVE_VIEW: self.live_view.supported,
            CAP_FUSION: False,  # Planned objective only; no implementation exists.
            CAP_CANON_EXPOSURE: False,  # Canon owns exposure and metering on the 30D.
            CAP_LIVE_IMAGE: False,  # No live image source for zebras.
            CAP_MULTI_FRAME: False,  # No multi-frame capture source.
        }
        self.status = "Ready"
        self._screens = self._build_screens()

    def _build_screens(self) -> dict[str, TileScreen]:
        fusion_na = "Fusion unavailable: planned objective, not implemented"

        def cap(name: str) -> str:
            return "Available" if self.capabilities[name] else "Unavailable"
        return {
            "emulsion": TileScreen(
                tile_id="emulsion",
                title="Emulsion",
                items=[
                    SettingItem(
                        "profile", "Profile", ItemKind.CHOICE,
                        EMULSION_PROFILES[0], list(EMULSION_PROFILES),
                        description="Film-inspired profile",
                        help=_h(
                            "Selects a film-inspired color and tone profile.",
                            "Use when you want a specific film look as a starting point.",
                            "Color response, contrast, and tonal rendering in the preview/develop path.",
                            "Stronger looks can reduce neutrality. Profiles are host previews; camera pipeline is not connected.",
                        ),
                    ),
                    SettingItem(
                        "grain", "Film Grain", ItemKind.CHOICE,
                        "Medium", ["Off", "Low", "Medium", "High"],
                        description="Grain rendering amount",
                        help=_h(
                            "Controls the amount of Film Grain added by the look.",
                            "Use for a textured film aesthetic or to mask minor noise.",
                            "Visible texture, especially in midtones and shadows.",
                            "More grain reduces fine detail clarity. Off keeps the cleanest image.",
                        ),
                    ),
                    SettingItem(
                        "halation", "Halation", ItemKind.TOGGLE, False,
                        description="Red glow near highlights",
                        help=_h(
                            "Halation simulates a soft reddish glow around bright highlights.",
                            "Use for cinematic highlight character in high-contrast scenes.",
                            "Bright edges and highlights gain a warm halo effect.",
                            "Can reduce edge clarity and look unnatural if overused.",
                        ),
                    ),
                    SettingItem(
                        "bloom", "Highlight Bloom", ItemKind.TOGGLE, False,
                        description="Soft highlight spread",
                        help=_h(
                            "Highlight Bloom softly spreads bright highlights into nearby areas.",
                            "Use for gentle highlight rolloff or a dreamy bright look.",
                            "Highlight transitions become softer and less harsh.",
                            "Too much bloom lowers perceived sharpness and can hide detail.",
                        ),
                    ),
                    SettingItem(
                        "push_pull", "Push/Pull", ItemKind.CHOICE,
                        "0 EV", ["-2 EV", "-1 EV", "0 EV", "+1 EV", "+2 EV"],
                        description="Development push/pull",
                        help=_h(
                            "Push/Pull simulates developing film brighter (push) or darker (pull).",
                            "Use push for underexposed scenes; pull for bright scenes or softer contrast.",
                            "Overall brightness, contrast, and grain/tonal character.",
                            "Pushing increases contrast and noise/grain appearance; pulling can flatten highlights.",
                        ),
                    ),
                ],
            ),
            "fusion": TileScreen(
                tile_id="fusion",
                title="Fusion",
                items=[
                    SettingItem(
                        "fusion_mode", "Mode", ItemKind.CHOICE,
                        "Off", ["Off", "12 MP", "24 MP"],
                        capability=CAP_FUSION,
                        capability_note=fusion_na,
                        description="Multi-frame fusion output",
                        help=_h(
                            "Selects the Fusion output mode for multi-frame capture.",
                            "Use when combining multiple frames for cleaner or higher-detail output.",
                            "Output size, capture workflow, and processing requirements.",
                            "More frames need steadier capture and more processing. Unavailable until implemented.",
                            fusion_na,
                        ),
                    ),
                    SettingItem(
                        "super_resolution", "Super Resolution", ItemKind.TOGGLE, False,
                        capability=CAP_FUSION,
                        capability_note=fusion_na,
                        description="Detail enhancement mode",
                        help=_h(
                            "Super Resolution combines frames to recover finer detail than a single frame.",
                            "Use on static subjects with careful alignment for extra detail.",
                            "Detail rendering, processing cost, and artifact risk.",
                            "Motion or misalignment can cause artifacts. Unavailable until implemented.",
                            fusion_na,
                        ),
                    ),
                    SettingItem(
                        "alignment", "Frame Alignment", ItemKind.CHOICE,
                        "Off", ["Off", "Stationary", "Aligned"],
                        capability=CAP_FUSION,
                        capability_note=fusion_na,
                        description="Frame alignment mode",
                        help=_h(
                            "Frame Alignment compensates for movement between frames before merging.",
                            "Use Stationary for tripod shots; Aligned for small hand movement.",
                            "Merge sharpness and ghosting/artifact behavior.",
                            "Alignment can fail on complex motion. Unavailable until implemented.",
                            fusion_na,
                        ),
                    ),
                    SettingItem(
                        "capture_count", "Frames", ItemKind.CHOICE,
                        "2", ["2", "4", "8"],
                        capability=CAP_FUSION,
                        capability_note=fusion_na,
                        description="Captured frames for fusion",
                        help=_h(
                            "Sets how many frames Fusion captures and combines.",
                            "Use more frames for noise reduction; fewer for speed and less motion risk.",
                            "Capture time, memory/processing load, and merge quality.",
                            "More frames increase motion blur/ghost risk. Unavailable until implemented.",
                            fusion_na,
                        ),
                    ),
                    SettingItem(
                        "status", "Status", ItemKind.INFO, "Planned only",
                        description="Roadmap status",
                        help=_h(
                            "Reports the current implementation status of Fusion.",
                            "Check before expecting multi-frame features to work.",
                            "No camera behavior; informational only.",
                            "Fusion is a planned objective, not an implemented camera feature.",
                            fusion_na,
                        ),
                    ),
                ],
            ),
            "exposure": TileScreen(
                tile_id="exposure",
                title="Exposure",
                items=[
                    SettingItem(
                        "ev_comp", "EV Comp", ItemKind.CHOICE,
                        "0.0", ["-2.0", "-1.0", "-0.5", "0.0", "+0.5", "+1.0", "+2.0"],
                        capability=CAP_CANON_EXPOSURE,
                        capability_note="Canon controls exposure and metering.",
                        description="Exposure compensation",
                        help=_h(
                            "EV Comp biases exposure brighter (+) or darker (-).",
                            "Use +EV for dark subjects/backlight; -EV to protect highlights.",
                            "Overall image brightness and highlight/shadow clipping risk.",
                            "Too much +EV clips highlights; too much -EV deepens shadow noise. Host-only setting.",
                        ),
                    ),
                    SettingItem(
                        "metering", "Metering", ItemKind.CHOICE,
                        "Evaluative", ["Evaluative", "Partial", "Spot"],
                        capability=CAP_CANON_EXPOSURE,
                        capability_note="Canon controls exposure and metering.",
                        description="Metering display mode",
                        help=_h(
                            "Metering selects how the scene is evaluated for exposure.",
                            "Evaluative for general scenes; Partial/Spot for difficult light.",
                            "Which scene areas influence exposure decisions.",
                            "Spot can miss overall balance; Evaluative can be fooled by strong backlight. Host-only setting.",
                        ),
                    ),
                    SettingItem(
                        "highlight_tone", "Highlight Tone", ItemKind.TOGGLE, False,
                        description="Preserve bright highlights",
                        help=_h(
                            "Highlight Tone prioritizes preserving detail in bright areas.",
                            "Use in high-contrast scenes with important highlights.",
                            "Highlight rolloff and clipping behavior.",
                            "May darken midtones slightly. Host-only setting; no camera control connected.",
                        ),
                    ),
                    SettingItem(
                        "zebra", "Zebras", ItemKind.TOGGLE, False,
                        capability=CAP_LIVE_IMAGE,
                        capability_note="Zebras require a live image source.",
                        description="Clipping warning overlay",
                        help=_h(
                            "Zebras overlay stripes on areas near or at clipping.",
                            "Use when setting exposure to avoid losing highlight detail.",
                            "A warning overlay only; it does not change image pixels.",
                            "Zebras indicate risk, not final output. Host-only preview aid.",
                        ),
                    ),
                ],
            ),
            "low_light": TileScreen(
                tile_id="low_light",
                title="Low Light",
                items=[
                    SettingItem(
                        "nr_strength", "NR Strength", ItemKind.CHOICE,
                        "Medium", ["Off", "Low", "Medium", "High"],
                        description="Noise reduction strength",
                        help=_h(
                            "NR Strength controls how aggressively noise is reduced.",
                            "Use higher values in dark, high-ISO scenes.",
                            "Luminance noise, fine detail, and texture.",
                            "Higher NR can smear detail and look waxy. Low/Off preserves texture.",
                        ),
                    ),
                    SettingItem(
                        "chroma_nr", "Chroma NR", ItemKind.TOGGLE, True,
                        description="Color noise reduction",
                        help=_h(
                            "Chroma NR reduces color speckles while keeping luminance detail.",
                            "Use in low light where color blotches appear in shadows.",
                            "Color noise in shadows and midtones.",
                            "Too much can dull subtle color. Usually safer than strong luminance NR.",
                        ),
                    ),
                    SettingItem(
                        "hot_pixel", "Hot Pixel", ItemKind.TOGGLE, True,
                        description="Hot-pixel removal",
                        help=_h(
                            "Hot Pixel removal detects and replaces bright stuck pixels.",
                            "Use for long exposures or high ISO where hot pixels appear.",
                            "Isolated bright pixel artifacts.",
                            "Overly aggressive removal can affect tiny star-like details. Host-only setting.",
                        ),
                    ),
                    SettingItem(
                        "multi_frame", "Multi-Frame Merge", ItemKind.CHOICE,
                        "Off", ["Off", "2 frames", "4 frames", "8 frames", "16 frames"],
                        capability=CAP_MULTI_FRAME,
                        capability_note="No multi-frame capture source is connected.",
                        description="Multi-frame noise merge",
                        help=_h(
                            "Multi-Frame Merge combines multiple exposures to reduce noise.",
                            "Use on static scenes or with alignment for cleaner low-light images.",
                            "Noise level, detail retention, and capture time.",
                            "More frames reduce noise but increase motion/ghost risk and processing. Host-only setting.",
                        ),
                    ),
                ],
            ),
            "develop": TileScreen(
                tile_id="develop",
                title="Develop",
                items=[
                    SettingItem(
                        "white_balance", "White Balance", ItemKind.CHOICE,
                        "Daylight",
                        ["Daylight", "Cloudy", "Shade", "Tungsten", "Fluorescent", "Custom"],
                        description="White balance preset",
                        help=_h(
                            "White Balance sets the neutral color temperature/tint reference.",
                            "Match the light source, or choose creatively for mood.",
                            "Overall color cast and neutral tones.",
                            "Wrong WB causes blue/orange or green/magenta casts. Custom needs careful tuning. Host-only.",
                        ),
                    ),
                    SettingItem(
                        "contrast", "Contrast", ItemKind.CHOICE,
                        "0", ["-2", "-1", "0", "+1", "+2"],
                        description="Contrast adjustment",
                        help=_h(
                            "Contrast adjusts separation between dark and bright tones.",
                            "Increase for punch; decrease for flat/log-like or soft scenes.",
                            "Tonal separation, shadow depth, and highlight intensity.",
                            "High contrast can clip shadows/highlights; low contrast can look dull.",
                        ),
                    ),
                    SettingItem(
                        "saturation", "Saturation", ItemKind.CHOICE,
                        "0", ["-2", "-1", "0", "+1", "+2"],
                        description="Saturation adjustment",
                        help=_h(
                            "Saturation controls color intensity.",
                            "Increase for vivid color; decrease for muted or neutral looks.",
                            "Color vividness across the image.",
                            "Too high causes unnatural skin tones and clipping; too low can look washed out.",
                        ),
                    ),
                    SettingItem(
                        "tone_curve", "Tone Curve", ItemKind.CHOICE,
                        "Standard", ["Standard", "Soft", "Hard", "Filmic"],
                        description="Tone curve selection",
                        help=_h(
                            "Tone Curve shapes how shadows, midtones, and highlights map.",
                            "Standard for normal use; Soft for portraits; Hard for punch; Filmic for rolloff.",
                            "Contrast shape, highlight rolloff, and shadow response.",
                            "Aggressive curves can clip or crush detail. Filmic may reduce midtone contrast.",
                        ),
                    ),
                    SettingItem(
                        "tone_strip", "Test tone strip", ItemKind.ACTION, "Run",
                        description="Contrast on a 16-step reference",
                        help=_h(
                            "Test tone strip applies the saved Contrast to a 16-step grey reference.",
                            "Use to see how Contrast shifts tones around middle gray.",
                            "Shadow and highlight separation in the strip only.",
                            "Host preview of one setting; no camera processing is run.",
                        ),
                    ),
                ],
            ),
            "system": TileScreen(
                tile_id="system",
                title="System",
                items=[
                    SettingItem(
                        "version", "Version", ItemKind.INFO, "0.1.0-dev",
                        description="Silver Lantern version",
                        help=_h(
                            "Shows the current Silver Lantern software version.",
                            "Check when reporting issues or comparing builds.",
                            "Informational only; no image settings change.",
                            "Host simulator build identifier; not camera firmware version.",
                        ),
                    ),
                    SettingItem(
                        "display", "Display", ItemKind.INFO, "320x240 logical",
                        description="Simulator display target",
                        help=_h(
                            "Shows the logical display size used by the UI.",
                            "Use to confirm layout targets the EOS 30D LCD constraints.",
                            "Informational only; rendering is fixed to this logical size.",
                            "This is a host simulator target, not a claim of camera framebuffer access.",
                        ),
                    ),
                    SettingItem(
                        "live_view_cap", "Live View", ItemKind.INFO, cap(CAP_LIVE_VIEW),
                        description="Capability status",
                        help=_h(
                            "Reports whether genuine sensor Live View is available.",
                            "Check before expecting live sensor preview.",
                            "No behavior unless hardware capability becomes verified and implemented.",
                            "Unavailable on EOS 30D until genuine sensor Live View is supported with evidence.",
                            "Unavailable until genuine sensor Live View is supported",
                        ),
                    ),
                    SettingItem(
                        "fusion_cap", "Fusion", ItemKind.INFO, cap(CAP_FUSION),
                        description="Capability status",
                        help=_h(
                            "Reports whether Fusion multi-frame features are available.",
                            "Check before planning multi-frame workflows.",
                            "No behavior; gated Fusion controls remain unavailable.",
                            "Fusion is a planned objective, not implemented in this build.",
                            fusion_na,
                        ),
                    ),
                    SettingItem(
                        "host_mode", "Host Only", ItemKind.INFO, "Simulator",
                        description="No camera controls connected",
                        help=_h(
                            "Indicates settings are host-simulator state, not camera controls.",
                            "Read this to avoid assuming camera behavior from UI changes.",
                            "Prevents over-claiming: UI changes do not drive camera hardware.",
                            "Camera connectivity, storage, and sensor paths are not connected in this simulator.",
                        ),
                    ),
                    SettingItem(
                        "about", "About", ItemKind.ACTION, "Open",
                        description="Project information",
                        help=_h(
                            "Shows project information for Silver Lantern.",
                            "Use to confirm this is the host GUI simulator.",
                            "Displays a status message; no files or hardware are touched.",
                            "Host-only simulator. No camera payloads, no sensor simulation.",
                        ),
                    ),
                ],
            ),
        }

    # --- public API ---

    def get_screen(self) -> str:
        return self.screen

    def get_home_index(self) -> int:
        return self.home_index

    def get_home_focus(self) -> int:
        return self.home_focus

    def is_live_view_focused(self) -> bool:
        return self.screen == Screen.HOME and self.home_focus == len(self.tiles)

    def get_active_tile(self) -> Optional[Tile]:
        if self.active_tile is None:
            return None
        for t in self.tiles:
            if t.id == self.active_tile:
                return t
        return None

    def get_active_screen(self) -> Optional[TileScreen]:
        if self.active_tile is None:
            return None
        return self._screens.get(self.active_tile)

    def get_detail_item(self) -> Optional[SettingItem]:
        if self.screen != Screen.DETAIL or self.active_tile is None or self.detail_key is None:
            return None
        screen = self._screens.get(self.active_tile)
        if screen is None:
            return None
        for item in screen.items:
            if item.key == self.detail_key:
                return item
        return None

    def get_setting(self, tile_id: str, key: str) -> SettingItem:
        screen = self._screens[tile_id]
        for item in screen.items:
            if item.key == key:
                return item
        raise KeyError(key)

    def handle_event(self, event: str) -> str:
        event = event.upper()
        if event not in {UP, DOWN, SET, BACK}:
            self.status = f"Ignored: {event}"
            return self.status
        if self.screen == Screen.HOME:
            return self._handle_home(event)
        if self.screen == Screen.TILE:
            return self._handle_tile(event)
        if self.screen == Screen.DETAIL:
            return self._handle_detail(event)
        return self.status

    # --- home ---

    def _home_focus_count(self) -> int:
        return len(self.tiles) + 1  # tiles + Live View shortcut

    def _sync_home_index(self) -> None:
        if self.home_focus < len(self.tiles):
            self.home_index = self.home_focus

    def _handle_home(self, event: str) -> str:
        count = self._home_focus_count()
        if event == UP:
            self.home_focus = (self.home_focus - 1) % count
            self._sync_home_index()
            self.status = self.live_view.label if self.is_live_view_focused() else self.tiles[self.home_index].label
        elif event == DOWN:
            self.home_focus = (self.home_focus + 1) % count
            self._sync_home_index()
            self.status = self.live_view.label if self.is_live_view_focused() else self.tiles[self.home_index].label
        elif event == SET:
            if self.is_live_view_focused():
                return self.activate_live_view()
            tile = self.tiles[self.home_index]
            self.screen = Screen.TILE
            self.active_tile = tile.id
            screen = self._screens[tile.id]
            screen.clamp(self.VISIBLE_SETTINGS)
            self.status = f"{tile.label} settings"
        elif event == BACK:
            self.status = "Home"
        return self.status

    # --- tile/settings ---

    def _handle_tile(self, event: str) -> str:
        screen = self.get_active_screen()
        if screen is None:
            self.screen = Screen.HOME
            self.active_tile = None
            self.status = "Home"
            return self.status
        if event == BACK:
            self.screen = Screen.HOME
            self.active_tile = None
            self.status = "Home"
            return self.status
        if not screen.items:
            self.status = "No settings"
            return self.status
        if event == UP:
            screen.selected = (screen.selected - 1) % len(screen.items)
            screen.clamp(self.VISIBLE_SETTINGS)
            self.status = screen.items[screen.selected].label
        elif event == DOWN:
            screen.selected = (screen.selected + 1) % len(screen.items)
            screen.clamp(self.VISIBLE_SETTINGS)
            self.status = screen.items[screen.selected].label
        elif event == SET:
            item = screen.items[screen.selected]
            self.screen = Screen.DETAIL
            self.detail_key = item.key
            self.draft = item.value
            if item.is_available(self):
                self.status = f"{item.label}: {item.display_value(self)}"
            else:
                self.status = item.unavailable_reason(self)
            screen.clamp(self.VISIBLE_SETTINGS)
        return self.status

    # --- detail/help ---

    def _close_detail(self) -> None:
        self.screen = Screen.TILE
        self.detail_key = None
        self.draft = None

    def _handle_detail(self, event: str) -> str:
        screen = self.get_active_screen()
        item = self.get_detail_item()
        if screen is None or item is None:
            self.screen = Screen.TILE if screen else Screen.HOME
            self.detail_key = None
            self.draft = None
            self.status = "Back"
            return self.status
        if event == BACK:  # MENU discards the uncommitted draft
            self._close_detail()
            self.status = item.label
            return self.status
        if not item.is_available(self):
            # Prevent accidental activation of unavailable features.
            self.status = item.unavailable_reason(self)
            return self.status
        if event in (UP, DOWN):  # dial changes the draft only
            if item.editable:
                self.draft = item.step(self.draft, 1 if event == DOWN else -1)
                self.status = f"{item.label}: {item.display_value(self)}"
        elif event == SET:
            if item.editable:  # SET commits the draft
                item.value = self.draft
                self._close_detail()
                self.status = f"{item.label}: {item.display_value(self)}"
            elif item.kind == ItemKind.ACTION:
                self.status = item.perform_action(self)
            else:
                self._close_detail()
                self.status = item.label
        return self.status

    # --- Live View shortcut ---

    def activate_live_view(self) -> str:
        """Bottom Live View shortcut: always visible, unavailable until supported."""
        if not self.live_view.supported:
            self.status = self.live_view.reason
            return self.status
        self.status = "Live View"
        return self.status

    # --- snapshot for renderer/tests ---

    def snapshot(self) -> dict:
        screen = self.get_active_screen()
        detail = self.get_detail_item()
        return {
            "screen": self.screen,
            "home_index": self.home_index,
            "home_focus": self.home_focus,
            "live_view_focused": self.is_live_view_focused(),
            "active_tile": self.active_tile,
            "detail_key": self.detail_key,
            "status": self.status,
            "live_view_supported": self.live_view.supported,
            "live_view_label": self.live_view.label,
            "tile_selected": screen.selected if screen else None,
            "detail_item": detail.key if detail else None,
            "settings": {
                tid: {it.key: it.display_value(self) for it in sc.items}
                for tid, sc in self._screens.items()
            },
        }
