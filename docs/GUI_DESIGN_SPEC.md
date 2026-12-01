# Silver Lantern GUI Design Specification

**Status:** `[SRC]` `[HOST]` host simulator reference only. No camera execution claim.  
**Worktree:** `gui-polish` (based on `gui/simulator` 2cc7aa2)  
**Date:** 2026-11-30

## 1. Scope

This document specifies the polished Silver Lantern 320x240 GUI reference
implementation in `simulator/`. It covers the visual system, layout, icon
library, contextual help, navigation, component behavior, and native-port
considerations for eventual DIGIC II C implementation.

The simulator is a host-only deterministic renderer. It does not touch camera
payloads, Canon firmware, sensor data, or hardware.

## 2. Display and rendering constraints

| Constraint | Value |
|---|---|
| Logical resolution | 320x240 pixels, RGB |
| Coordinate system | Integer pixel coordinates, origin top-left |
| Font | Built-in 5x7 bitmap font, ASCII 32-126, scale 1 or 2, 1px spacing |
| Icons | Original 24x24 1-bit bitmaps defined in code |
| Drawing primitives | Filled/outlined rectangles, lines, ellipses, bitmap text, bitmap icons, pixel plots |
| External assets | None. No scalable fonts, no external icon packs, no AI-generated artwork |
| Compositing | None required beyond opaque drawing into RGB buffer |
| Determinism | Same state produces same RGB bytes |

## 3. Palette

Photographic-instrument aesthetic: charcoal, silver, amber.

| Name | RGB | Use |
|---|---:|---|
| `CHARCOAL` | (28, 30, 34) | Main background |
| `CHARCOAL_2` | (40, 43, 48) | Header/footer/panel background |
| `CHARCOAL_3` | (54, 58, 64) | Selected fill, borders, separators |
| `CHARCOAL_4` | (72, 77, 85) | Subtle diagram/outline accents |
| `SILVER` | (214, 216, 220) | Primary text, selected-adjacent labels |
| `SILVER_DIM` | (156, 161, 168) | Secondary text, descriptions, hints |
| `AMBER` | (212, 160, 72) | Focus, active values, brand, key accents |
| `AMBER_DIM` | (132, 98, 46) | Header rule, secondary amber accents |
| `AMBER_BG` | (74, 58, 34) | Reserved for amber-tinted backgrounds |
| `RED_DIM` | (170, 86, 86) | Unavailable/gated/error state |
| `GREEN_DIM` | (110, 150, 110) | Available/ready badge |
| `CYAN_DIM` | (110, 150, 160) | Host-only/simulator badge |

Contrast is maintained by using `SILVER`/`AMBER` on dark charcoal backgrounds.
Unavailable features use `RED_DIM` and are never rendered as active amber.

## 4. Typography

- **Font:** 5x7 bitmap glyphs, hardcoded in `simulator/render.py`.
- **Scale 2:** Header brand only ("SILVER LANTERN"), 10x14px per glyph cell.
- **Scale 1:** All other UI text, 5x7px glyph, 1px spacing, 6px advance.
- **Text width:** `len(text) * 6 - 1` pixels at scale 1.
- **Clamping:** `_clamp_text` truncates with `...` when text exceeds max pixels.
- **Wrapping:** `wrap_text` performs word wrapping for detail/help content.
- **Long strings:** All rendered text is bounded to available pixel width; no
  out-of-bounds writes.

## 5. Icon library

Original 24x24 1-bit bitmaps in `simulator/icons.py`. Each icon is 24 rows of
24-bit integers (MSB left). Programmatic, deterministic, no external assets.

| Icon | Tile | Concept | Visual |
|---|---|---|---|
| `EMULSION` | Emulsion | Film roll/strip | Film strip with sprocket holes and frame windows |
| `FUSION` | Fusion | Layered photographs | Three offset overlapping photo frames |
| `EXPOSURE` | Exposure | Aperture/exposure | Aperture/iris-style opening |
| `LOW_LIGHT` | Low Light | Moon and stars | Crescent moon with small stars |
| `DEVELOP` | Develop | Adjustment sliders | Three horizontal slider tracks with knobs |
| `SYSTEM` | System | Gear/settings | Gear/cog outline with center hub |

Icon colors: `AMBER` when tile selected, `SILVER_DIM` otherwise.

## 6. Layout

### 6.1 Common

- **Header (y 0-28):** `CHARCOAL_2` background, amber bottom rule. Brand left,
  screen label right.
- **Footer (y 210-239):** `CHARCOAL_2` background, top separator. Live View
  shortcut left, navigation hint right. Hint is clamped to available width to
  prevent overlap with Live View label.
- **Content area:** y 29-209.

### 6.2 Home screen

- 2 columns x 3 rows of tiles.
- Tile area starts at y 34, 8px margins, 6px gap, 52px tile height.
- Each tile: icon (24x24), uppercase label, short description, state badge
  (`READY`/`GATED`/`HOST`), selection chevron.
- Selected tile: `CHARCOAL_3` fill, `AMBER` outline + outer `AMBER_DIM` outline,
  amber label/icon.

### 6.3 Tile/settings screen

- Title and category description below header.
- Up to 5 visible setting rows, 28px row height.
- Row: prefix/label left, value right, description or unavailable reason below.
- Selected row: amber outline, outer accent, amber label/value.
- Unavailable row value/reason: `RED_DIM`.
- Scroll indicators `^`/`v` when list extends beyond visible area.

### 6.4 Detail/help screen

- Setting name and current value in title row.
- Badges: `HOST-ONLY`/`AVAILABLE`/`UNAVAILABLE` and `ADJUSTABLE`/`ACTION`/`INFO`.
- Help sections in order: `WHAT`, `WHEN`, `AFFECTS`, `TRADEOFFS`, and
  `WHY UNAVAILABLE` or `NOTE` when applicable.
- Word-wrapped text; truncation with `...` if content exceeds available space.
- Educational diagram drawn in remaining space when applicable.

## 7. Navigation and input

Logical input events only, per AGENTS.md hardware model: `UP`, `DOWN`, `SET`,
`BACK`. UP/DOWN are logical navigation events mapped from physical controls, not
physical buttons.

| Screen | UP/DOWN | SET | BACK |
|---|---|---|---|
| Home | Move focus across 6 tiles + Live View shortcut (wrap) | Open tile, or activate Live View shortcut | Safe no-op/status "Home" |
| Tile | Move setting selection (wrap) | Open detail/help screen for selected setting | Return to Home |
| Detail | Adjust value up/down (both directions, wrap for choices) | Cycle/toggle/activate value | Return to Tile |

Unavailable features cannot be activated or adjusted from detail view; they
report the unavailable reason.

## 8. Contextual help content

Every setting has `HelpContent`: `what`, `when`, `affects`, `tradeoffs`, and
optional `unavailable`. Help is accessible through existing logical controls by
pressing `SET` on any setting row to open its detail screen.

Required terminology preserved exactly in labels/help: **Halation**,
**Multi-Frame Merge**, **Super Resolution**, **Zebras**, **Film Grain**,
**Push/Pull**, **Frame Alignment**, **Chroma NR**, **Highlight Bloom**.

Help text identifies host-only simulator state where settings are not connected
to camera controls.

## 9. Educational diagrams

Small deterministic diagrams are rendered in detail screens where they improve
understanding. They use simple shapes, pixel plots, and text labels.

| Setting | Diagram |
|---|---|
| Film Grain | Off/Low/High grain density comparison |
| Halation | Bright edge with red glow indication |
| Highlight Bloom | Soft highlight spread |
| Multi-Frame Merge | Noisy frames merged to cleaner result |
| Zebras | Clipping warning stripe overlay |
| EV Comp | -1/0/+1 exposure brightness comparison |
| Tone Curve | Simple curve mapping input to output |
| Frame Alignment | Misaligned frames before alignment |
| Super Resolution | Coarse vs finer detail grid |

Diagrams are explanatory only. They never simulate genuine sensor Live View or
misrepresent unavailable photographic capabilities.

## 10. Capability and safety behavior

- Live View is always visible as bottom shortcut and always unavailable by
  default. Activating it reports: "Unavailable until genuine sensor Live View is
  supported".
- Fusion controls are capability-gated (`CAP_FUSION = False`): displayed as
  Unavailable, red styling, cannot be changed by SET/UP/DOWN.
- System screen reports capability status and host-only mode.
- No simulated sensor Live View, no fake camera control, no hardware claims.

## 11. Native-port considerations

The GUI is designed so the rendering and state model can be ported to portable C
for DIGIC II. The Python implementation is the host reference; no C port is
implemented in this assignment.

### 11.1 Portable design choices

- **Fixed 320x240 RGB logical buffer.** No dynamic layout.
- **Integer coordinates only.** All layout uses integer pixel positions.
- **Bitmap font.** 5x7 glyph table can be a `static const uint8_t font[96][7]`.
- **Bitmap icons.** 24x24 icons can be `static const uint32_t icon[24]` per icon.
- **No heap in render path.** Current Python renderer allocates an image buffer;
  C port should render into a caller-provided 320x240 RGB565/RGB888 buffer.
- **No floating point required.** UI has no float layout or animation math.
- **Simple primitives.** Rect fill/outline, hline/vline, pixel set, bitmap blit,
  text draw, small ellipse for diagrams.
- **Bounded strings.** All user-visible strings are short and known at compile
  time except dynamic values; clamp/wrap operates on fixed max widths.
- **State machine.** `GuiApp` maps cleanly to a C struct with fixed-size arrays.

### 11.2 Estimated graphical resource requirements

Estimates are for static/read-only assets and core UI state; they do not include
framebuffer, platform adapter, or camera firmware integration.

| Resource | Estimate | Notes |
|---|---:|---|
| 5x7 font table | 672 bytes | 96 glyphs * 7 bytes |
| 6 icons @ 24x24 1-bit | 432 bytes | 6 * 24 * 3 bytes (packed) or 576 bytes as uint32 rows |
| UI strings/help text | ~6-10 KB | Depends on compression/storage; plain C strings are feasible |
| GUI state struct | < 2 KB | Tile/item state, selections, capability flags |
| RGB888 framebuffer | 225 KB | 320*240*3, platform-provided; not owned by GUI logic |
| RGB565 framebuffer | 150 KB | Alternative if platform uses 16-bit LCD |
| Render scratch | < 1 KB | Stack/local variables only if no dynamic wrapping buffers |

For DIGIC II, the 225 KB RGB888 framebuffer is the dominant cost and must be
platform-provided per Platform Contract v0.2 budget constraints. The GUI logic
and assets themselves fit comfortably in small static storage.

### 11.3 Porting risks

- Platform Contract v0.2 display/input APIs are proposed, not implemented.
- DIGIC II memory budgets are constrained; framebuffer placement is unverified.
- Text wrapping in C should use fixed line buffers to avoid heap allocation.
- Diagram rendering should remain optional/compile-time selectable for memory.
- Any camera-facing behavior remains `[HOST]` until hardware evidence exists.
