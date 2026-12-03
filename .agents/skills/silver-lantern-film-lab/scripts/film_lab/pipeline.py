"""Continuous parametric photographic look pipeline.

All LUT resolutions (17^3, 33^3, 65^3) and direct image renders evaluate the same
continuous transformation defined by a LookSpec. Spatial/stochastic film traits
(grain, halation, bloom, NR) are stored separately in SpatialFilmSpec and never
baked into the 3D LUT.
"""

from __future__ import annotations

from dataclasses import dataclass, field, asdict
from typing import Dict, List, Optional, Tuple, Any
import copy
import json
import numpy as np

from .colorspace import (
    ColorSpaceSpec,
    SRGB_SPEC,
    srgb_to_linear,
    linear_to_srgb,
    linear_luma,
    linear_srgb_to_oklab,
    oklab_to_linear_srgb,
    oklab_to_oklch,
    oklch_to_oklab,
    smooth_gamut_map_linear,
    validate_color_space_compatibility,
)


# Canonical OKLCh hue anchor centers (degrees) for smooth selective color edits
HUE_ANCHORS_DEG: Dict[str, float] = {
    "red": 28.0,
    "orange": 58.0,
    "yellow": 98.0,
    "green": 142.0,
    "cyan": 195.0,
    "blue": 258.0,
    "magenta": 328.0,
}

HUE_ANCHOR_WIDTH_DEG: Dict[str, float] = {
    "red": 26.0,
    "orange": 24.0,
    "yellow": 24.0,
    "green": 30.0,
    "cyan": 28.0,
    "blue": 32.0,
    "magenta": 30.0,
}


@dataclass
class ToneCurveSpec:
    """1D film-inspired H&D characteristic curve & exposure shaping."""

    exposure_ev: float = 0.0
    contrast: float = 1.0             # Midtone slope around pivot (1.0 = neutral)
    pivot: float = 0.18               # Linear mid-grey pivot
    black_lift: float = 0.0           # Lifted matte black floor [0.0 .. 0.12]
    shadow_toe: float = 0.0           # Soft shadow toe lift [-0.3 .. +0.5]
    highlight_rolloff: float = 0.0    # Filmic shoulder compression [0.0 .. 1.0]
    white_ceiling: float = 1.0        # Printed paper white ceiling [0.85 .. 1.0]
    channel_gamma: Tuple[float, float, float] = (1.0, 1.0, 1.0)     # Per-channel slope bias
    channel_lift: Tuple[float, float, float] = (0.0, 0.0, 0.0)      # Per-channel toe offset
    channel_gain: Tuple[float, float, float] = (1.0, 1.0, 1.0)      # Per-channel highlight gain
    # Optional custom 1D sRGB shaper control points: [(x0, y0), ...] monotonically increasing
    custom_shaper_points: List[Tuple[float, float]] = field(default_factory=list)


@dataclass
class SelectiveColorSpec:
    """Perceptual OKLCh selective hue rotation, hue-dependent sat, and luma-dependent sat."""

    global_saturation: float = 1.0
    vibrance: float = 0.0             # Boosts low-chroma colors more than high-chroma [-0.5 .. +0.6]
    # Selective hue shifts in degrees per named hue anchor
    hue_shift_deg: Dict[str, float] = field(default_factory=dict)
    # Selective saturation multipliers (1.0 = neutral, 0.8 = -20%, 1.2 = +20%)
    hue_saturation: Dict[str, float] = field(default_factory=dict)
    # Selective lightness deltas per hue anchor (in OKLab L units, e.g. -0.05 .. +0.05)
    hue_lightness: Dict[str, float] = field(default_factory=dict)
    # Luminance-dependent saturation multipliers
    shadow_saturation: float = 1.0
    midtone_saturation: float = 1.0
    highlight_saturation: float = 1.0


@dataclass
class SplitToneSpec:
    """Exposure-dependent color separation (shadows / midtones / highlights in OKLab a,b)."""

    # Each (a_shift, b_shift) in OKLab units (typical creative range -0.04 .. +0.04)
    # +a = magenta/red, -a = green/cyan; +b = warm yellow, -b = cool blue
    shadow_ab: Tuple[float, float] = (0.0, 0.0)
    midtone_ab: Tuple[float, float] = (0.0, 0.0)
    highlight_ab: Tuple[float, float] = (0.0, 0.0)
    shadow_pivot: float = 0.56        # OKLab L below which shadow tint acts smoothly
    highlight_pivot: float = 0.68     # OKLab L above which highlight tint acts smoothly


@dataclass
class MonochromeSpec:
    """Black-and-white emulsion spectral sensitivity mixer and print toning."""

    enabled: bool = False
    # Spectral channel weights (normalized internally if sum > 0)
    channel_weights: Tuple[float, float, float] = (0.2126729, 0.7151522, 0.0721750)
    # Optional darkroom print toning (OKLab a, b tint for shadows/highlights)
    toning_strength: float = 0.0
    shadow_tone_ab: Tuple[float, float] = (0.0, 0.0)
    highlight_tone_ab: Tuple[float, float] = (0.0, 0.0)


@dataclass
class SpatialFilmSpec:
    """Non-LUT spatial & stochastic physical film parameters (for Silver Lantern .film recipes)."""

    grain_intensity: float = 0.0        # 0..1
    grain_size: float = 1.0             # >= 1.0 coarser
    exposure_dependent_grain: str = (
        "Midtone-peaked silver-halide grain (strongest around 18-50% luminance, "
        "tapering smoothly in deep shadows and specular highlights)."
    )
    halation_intensity: float = 0.0     # 0..1
    halation_radius: float = 3.0        # pixels (reference ~2000px long edge)
    bloom: float = 0.0                  # 0..1
    chroma_nr: float = 0.0              # 0..1
    luma_nr: float = 0.0                # 0..1
    notes: str = ""


@dataclass
class LookSpec:
    """Complete continuous photographic look definition (serializable, versionable)."""

    name: str = "Neutral"
    slug: str = "neutral"
    category: str = "custom"            # film_stock | reference_match | natural_language | custom
    description: str = "Identity sRGB transformation."
    mood: str = "Neutral, faithful rendering."
    input_space: ColorSpaceSpec = field(default_factory=lambda: SRGB_SPEC)
    output_space: ColorSpaceSpec = field(default_factory=lambda: SRGB_SPEC)

    # White balance & 3x3 cross-channel spectral/dye matrix (applied in linear sRGB)
    wb_gains: Tuple[float, float, float] = (1.0, 1.0, 1.0)
    color_matrix: Tuple[
        Tuple[float, float, float],
        Tuple[float, float, float],
        Tuple[float, float, float],
    ] = (
        (1.0, 0.0, 0.0),
        (0.0, 1.0, 0.0),
        (0.0, 0.0, 1.0),
    )

    tone: ToneCurveSpec = field(default_factory=ToneCurveSpec)
    selective: SelectiveColorSpec = field(default_factory=SelectiveColorSpec)
    split_tone: SplitToneSpec = field(default_factory=SplitToneSpec)
    monochrome: MonochromeSpec = field(default_factory=MonochromeSpec)
    spatial: SpatialFilmSpec = field(default_factory=SpatialFilmSpec)

    gamut_knee: float = 0.025
    # Provenance & research metadata
    intended_stock_or_look: str = ""
    processing_assumptions: List[str] = field(default_factory=lambda: [
        "Input and output are display-referred sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).",
        "Assumes well-exposed, daylight-balanced digital camera output unless stated otherwise.",
        "Spatial effects (grain, halation, bloom) are excluded from the 3D LUT and exported separately.",
    ])
    research_sources: List[str] = field(default_factory=list)
    approximation_confidence: str = "medium"
    known_limitations: List[str] = field(default_factory=list)
    recommended_exposure_ev: float = 0.0
    recommended_wb_kelvin: int = 5500
    version: int = 1
    parent_version: Optional[int] = None
    change_summary: str = "Initial look creation."

    def is_identity(self) -> bool:
        """Fast check for exact identity parameters."""
        if self.monochrome.enabled:
            return False
        if self.wb_gains != (1.0, 1.0, 1.0):
            return False
        ident_m = ((1.0, 0.0, 0.0), (0.0, 1.0, 0.0), (0.0, 0.0, 1.0))
        if self.color_matrix != ident_m:
            return False
        t = self.tone
        if (
            t.exposure_ev != 0.0
            or t.contrast != 1.0
            or t.black_lift != 0.0
            or t.shadow_toe != 0.0
            or t.highlight_rolloff != 0.0
            or t.white_ceiling != 1.0
            or t.channel_gamma != (1.0, 1.0, 1.0)
            or t.channel_lift != (0.0, 0.0, 0.0)
            or t.channel_gain != (1.0, 1.0, 1.0)
            or len(t.custom_shaper_points) > 0
        ):
            return False
        s = self.selective
        if (
            s.global_saturation != 1.0
            or s.vibrance != 0.0
            or any(abs(v) > 1e-12 for v in s.hue_shift_deg.values())
            or any(abs(v - 1.0) > 1e-12 for v in s.hue_saturation.values())
            or any(abs(v) > 1e-12 for v in s.hue_lightness.values())
            or s.shadow_saturation != 1.0
            or s.midtone_saturation != 1.0
            or s.highlight_saturation != 1.0
        ):
            return False
        st = self.split_tone
        if (
            st.shadow_ab != (0.0, 0.0)
            or st.midtone_ab != (0.0, 0.0)
            or st.highlight_ab != (0.0, 0.0)
        ):
            return False
        return True

    def clone(self) -> "LookSpec":
        return copy.deepcopy(self)

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)

    def to_json(self, indent: int = 2) -> str:
        return json.dumps(self.to_dict(), indent=indent)

    @classmethod
    def from_dict(cls, data: Dict[str, Any]) -> "LookSpec":
        d = copy.deepcopy(data)
        if "input_space" in d and isinstance(d["input_space"], dict):
            ispec = d["input_space"]
            ispec["domain_min"] = tuple(ispec.get("domain_min", (0.0, 0.0, 0.0)))
            ispec["domain_max"] = tuple(ispec.get("domain_max", (1.0, 1.0, 1.0)))
            d["input_space"] = ColorSpaceSpec(**ispec)
        if "output_space" in d and isinstance(d["output_space"], dict):
            ospec = d["output_space"]
            ospec["domain_min"] = tuple(ospec.get("domain_min", (0.0, 0.0, 0.0)))
            ospec["domain_max"] = tuple(ospec.get("domain_max", (1.0, 1.0, 1.0)))
            d["output_space"] = ColorSpaceSpec(**ospec)
        if "wb_gains" in d:
            d["wb_gains"] = tuple(float(v) for v in d["wb_gains"])
        if "color_matrix" in d:
            d["color_matrix"] = tuple(tuple(float(v) for v in row) for row in d["color_matrix"])
        if "tone" in d and isinstance(d["tone"], dict):
            td = d["tone"]
            for k in ("channel_gamma", "channel_lift", "channel_gain"):
                if k in td:
                    td[k] = tuple(float(v) for v in td[k])
            if "custom_shaper_points" in td:
                td["custom_shaper_points"] = [tuple(float(v) for v in pt) for pt in td["custom_shaper_points"]]
            d["tone"] = ToneCurveSpec(**td)
        if "selective" in d and isinstance(d["selective"], dict):
            d["selective"] = SelectiveColorSpec(**d["selective"])
        if "split_tone" in d and isinstance(d["split_tone"], dict):
            sd = d["split_tone"]
            for k in ("shadow_ab", "midtone_ab", "highlight_ab"):
                if k in sd:
                    sd[k] = tuple(float(v) for v in sd[k])
            d["split_tone"] = SplitToneSpec(**sd)
        if "monochrome" in d and isinstance(d["monochrome"], dict):
            md = d["monochrome"]
            for k in ("channel_weights", "shadow_tone_ab", "highlight_tone_ab"):
                if k in md:
                    md[k] = tuple(float(v) for v in md[k])
            d["monochrome"] = MonochromeSpec(**md)
        if "spatial" in d and isinstance(d["spatial"], dict):
            d["spatial"] = SpatialFilmSpec(**d["spatial"])
        return cls(**d)


# ---------------------------------------------------------------------------
# Continuous Mathematical Operators
# ---------------------------------------------------------------------------

def _angular_distance_deg(h: np.ndarray, center: float) -> np.ndarray:
    """Shortest signed angular distance in [-180, 180] degrees."""
    return (h - center + 180.0) % 360.0 - 180.0


def _apply_tone_1d_linear(rgb_lin: np.ndarray, tone: ToneCurveSpec) -> np.ndarray:
    """Apply filmic 1D H&D characteristic curve in linear light."""
    x = np.asarray(rgb_lin, dtype=np.float64)

    # 1. Exposure gain in linear light (stops)
    if tone.exposure_ev != 0.0:
        x = x * (2.0 ** tone.exposure_ev)

    # 2. Per-channel linear gain (highlight color balance)
    cg = np.asarray(tone.channel_gain, dtype=np.float64)
    if not np.allclose(cg, 1.0):
        x = x * cg

    # Preserve sign/non-negativity cleanly before power curves
    x = np.maximum(x, 0.0)

    # 3. Soft shadow toe lift (film base / toe curve with finite C1 slope at x=0)
    if abs(tone.shadow_toe) > 1e-12:
        toe = float(np.clip(tone.shadow_toe, -0.45, 0.75))
        xc = np.clip(x, 0.0, 1.0)
        if toe >= 0.0:
            # Smooth rational toe lift: exact 0 at x=0, finite slope (no infinite-derivative kink)
            soft_lift = (xc * (1.0 + 0.18) / (xc + 0.18)) - xc
            x = x + toe * 0.55 * soft_lift * np.exp(-1.8 * xc)
        else:
            # Smooth shadow deepening with finite slope near 0
            deepen = 1.0 - (-toe) * 0.65 * np.exp(-3.2 * xc)
            x = x * np.clip(deepen, 0.25, 1.0)

    # 4. Contrast around linear mid-grey pivot + per-channel gamma (C1 regularized near 0)
    pivot = float(np.clip(tone.pivot, 0.05, 0.50))
    ch_gamma = np.asarray(tone.channel_gamma, dtype=np.float64)
    eff_contrast = float(tone.contrast) * ch_gamma
    if not np.allclose(eff_contrast, 1.0):
        # Smooth offset keeps derivative strictly finite at x=0 when eff_contrast < 1.0
        soft_eps = 0.0035
        x0_val = pivot * np.power(soft_eps / pivot, eff_contrast)
        x_pow = pivot * np.power((x + soft_eps) / pivot, eff_contrast) - x0_val
        # Renormalize gently so pivot maps near pivot
        x_at_p = pivot * np.power((pivot + soft_eps) / pivot, eff_contrast) - x0_val
        x = np.maximum(x_pow * (pivot / np.maximum(x_at_p, 1e-6)), 0.0)
        x = np.where(rgb_lin <= 0.0, 0.0, x)

    # 5. Filmic highlight shoulder compression (rational Reinhard-like soft shoulder)
    hr = float(np.clip(tone.highlight_rolloff, 0.0, 1.0))
    if hr > 1e-12:
        # Smoothly compresses highlights above midtones while keeping mid-grey ~unchanged
        k = 1.6 * hr
        # Normalized so x=1 maps smoothly toward 1/(1+0) when rescaled, with soft compression
        shoulder = x * (1.0 + k * 0.35) / (1.0 + k * x)
        # Renormalize shoulder at x=1 only partially so high values genuinely roll off softly
        s_at_1 = (1.0 + k * 0.35) / (1.0 + k)
        shoulder_norm = shoulder / max(s_at_1, 1e-6)
        # Blend progressively above linear 0.18 so shadows stay untouched
        mask = np.clip((x - 0.12) / 0.88, 0.0, 1.0)
        mask = mask * mask * (3.0 - 2.0 * mask)
        x = x * (1.0 - hr * mask) + shoulder_norm * (hr * mask)

    # 6. Per-channel toe lift (e.g. subtle warm/cool shadow density floor)
    cl = np.asarray(tone.channel_lift, dtype=np.float64)
    if not np.allclose(cl, 0.0):
        x = x + cl * np.exp(-3.0 * np.clip(x, 0.0, 2.0))

    # 7. Matte black lift & paper white ceiling in linear space (applied gently)
    bl = float(np.clip(tone.black_lift, 0.0, 0.15))
    wc = float(np.clip(tone.white_ceiling, 0.75, 1.0))
    if bl > 0.0 or wc < 1.0:
        # Map linear [0, 1] -> [bl_lin, wc_lin] smoothly
        bl_lin = float(srgb_to_linear(np.array([bl]))[0])
        wc_lin = float(srgb_to_linear(np.array([wc]))[0])
        x = bl_lin + x * (wc_lin - bl_lin)

    return x


def _apply_custom_shaper_srgb(rgb_srgb: np.ndarray, points: List[Tuple[float, float]]) -> np.ndarray:
    """Apply monotonic piecewise-cubic (PCHIP-like Hermite) 1D shaper curve in sRGB."""
    if len(points) < 2:
        return rgb_srgb
    pts = sorted(points, key=lambda p: p[0])
    xs = np.array([p[0] for p in pts], dtype=np.float64)
    ys = np.array([p[1] for p in pts], dtype=np.float64)
    # Fritsch-Carlson monotone cubic Hermite interpolation (pure NumPy, C1 smooth)
    n = len(xs)
    dx = np.diff(xs)
    dy = np.diff(ys)
    if np.any(dx <= 0):
        raise ValueError("custom_shaper_points x coordinates must be strictly increasing.")
    m = dy / dx
    d = np.zeros(n, dtype=np.float64)
    d[0] = m[0]
    d[-1] = m[-1]
    for i in range(1, n - 1):
        if m[i - 1] * m[i] <= 0:
            d[i] = 0.0
        else:
            w1 = 2.0 * dx[i] + dx[i - 1]
            w2 = dx[i] + 2.0 * dx[i - 1]
            d[i] = (w1 + w2) / (w1 / m[i - 1] + w2 / m[i])

    x_in = np.clip(rgb_srgb, xs[0], xs[-1])
    idx = np.clip(np.searchsorted(xs, x_in, side="right") - 1, 0, n - 2)
    h = xs[idx + 1] - xs[idx]
    t = (x_in - xs[idx]) / h
    t2 = t * t
    t3 = t2 * t
    h00 = 2 * t3 - 3 * t2 + 1
    h10 = t3 - 2 * t2 + t
    h01 = -2 * t3 + 3 * t2
    h11 = t3 - t2
    return h00 * ys[idx] + h10 * h * d[idx] + h01 * ys[idx + 1] + h11 * h * d[idx + 1]


def _apply_selective_and_split_oklab(
    rgb_lin: np.ndarray,
    selective: SelectiveColorSpec,
    split: SplitToneSpec,
    mono: MonochromeSpec,
) -> np.ndarray:
    """Apply perceptual OKLab/OKLCh selective hue/sat/luma, split toning, and monochrome."""
    if mono.enabled:
        w = np.asarray(mono.channel_weights, dtype=np.float64)
        w_sum = float(np.sum(w))
        if w_sum > 1e-9:
            w = w / w_sum
        else:
            w = np.array([0.2126729, 0.7151522, 0.0721750], dtype=np.float64)
        y = np.clip(
            w[0] * rgb_lin[..., 0] + w[1] * rgb_lin[..., 1] + w[2] * rgb_lin[..., 2],
            0.0,
            None,
        )
        gray_lin = np.stack([y, y, y], axis=-1)
        if mono.toning_strength <= 1e-9:
            return gray_lin
        ok = linear_srgb_to_oklab(gray_lin)
        L = ok[..., 0]
        # Smooth tonal weighting (zero at pure black and pure white so paper base stays clean)
        end_fade = np.sin(np.pi * np.clip(L, 0.0, 1.0)) ** 0.7
        w_hi = np.clip((L - 0.35) / 0.55, 0.0, 1.0)
        w_hi = w_hi * w_hi * (3.0 - 2.0 * w_hi)
        w_sh = 1.0 - w_hi
        sa, sb = mono.shadow_tone_ab
        ha, hb = mono.highlight_tone_ab
        s = float(mono.toning_strength)
        ok[..., 1] = ok[..., 1] + s * end_fade * (w_sh * sa + w_hi * ha)
        ok[..., 2] = ok[..., 2] + s * end_fade * (w_sh * sb + w_hi * hb)
        return oklab_to_linear_srgb(ok)

    # Check if any OKLab stage is active
    has_selective = (
        selective.global_saturation != 1.0
        or selective.vibrance != 0.0
        or bool(selective.hue_shift_deg)
        or bool(selective.hue_saturation)
        or bool(selective.hue_lightness)
        or selective.shadow_saturation != 1.0
        or selective.midtone_saturation != 1.0
        or selective.highlight_saturation != 1.0
    )
    has_split = (
        split.shadow_ab != (0.0, 0.0)
        or split.midtone_ab != (0.0, 0.0)
        or split.highlight_ab != (0.0, 0.0)
    )
    if not has_selective and not has_split:
        return rgb_lin

    ok = linear_srgb_to_oklab(rgb_lin)
    lch = oklab_to_oklch(ok)
    L = lch[..., 0]
    C = lch[..., 1]
    H = lch[..., 2]

    # Smooth chroma gate so achromatic neutrals never receive spurious hue-sector jumps
    chroma_gate = np.clip(C / 0.025, 0.0, 1.0)
    chroma_gate = chroma_gate * chroma_gate * (3.0 - 2.0 * chroma_gate)

    # 1. Selective hue rotation, hue-dependent saturation, hue-dependent lightness
    dH = np.zeros_like(H)
    sat_mult = np.ones_like(C)
    dL = np.zeros_like(L)

    for name, center in HUE_ANCHORS_DEG.items():
        width = HUE_ANCHOR_WIDTH_DEG[name]
        hs = selective.hue_shift_deg.get(name, 0.0)
        hm = selective.hue_saturation.get(name, 1.0)
        hl = selective.hue_lightness.get(name, 0.0)
        if abs(hs) < 1e-12 and abs(hm - 1.0) < 1e-12 and abs(hl) < 1e-12:
            continue
        dist = _angular_distance_deg(H, center)
        w = np.exp(-0.5 * (dist / width) ** 2) * chroma_gate
        if abs(hs) >= 1e-12:
            dH = dH + w * hs
        if abs(hm - 1.0) >= 1e-12:
            sat_mult = sat_mult * (1.0 + w * (hm - 1.0))
        if abs(hl) >= 1e-12:
            dL = dL + w * hl

    H_new = (H + dH) % 360.0
    L_new = np.clip(L + dL, 0.0, 1.2)

    # 2. Global saturation + vibrance (low-chroma selective boost)
    sat_mult = sat_mult * float(selective.global_saturation)
    if abs(selective.vibrance) > 1e-12:
        # Higher boost for gentle colors, tapering smoothly for already saturated colors
        vib_weight = np.exp(-((C / 0.14) ** 2))
        sat_mult = sat_mult * np.maximum(0.0, 1.0 + selective.vibrance * vib_weight)

    # 3. Luminance-dependent saturation (smooth 3-zone partition of OKLab L in [0, 1])
    if (
        selective.shadow_saturation != 1.0
        or selective.midtone_saturation != 1.0
        or selective.highlight_saturation != 1.0
    ):
        Lc = np.clip(L_new, 0.0, 1.0)
        w_sh = np.clip((0.40 - Lc) / 0.40, 0.0, 1.0)
        w_sh = w_sh * w_sh * (3.0 - 2.0 * w_sh)
        w_hi = np.clip((Lc - 0.62) / 0.38, 0.0, 1.0)
        w_hi = w_hi * w_hi * (3.0 - 2.0 * w_hi)
        w_mid = np.clip(1.0 - w_sh - w_hi, 0.0, 1.0)
        luma_sat = (
            w_sh * selective.shadow_saturation
            + w_mid * selective.midtone_saturation
            + w_hi * selective.highlight_saturation
        )
        sat_mult = sat_mult * luma_sat

    C_new = np.maximum(0.0, C * sat_mult)
    ok_new = oklch_to_oklab(np.stack([L_new, C_new, H_new], axis=-1))

    # 4. Exposure-dependent color separation (3-way shadow / midtone / highlight split tone)
    if has_split:
        Lc = np.clip(ok_new[..., 0], 0.0, 1.0)
        sp = float(np.clip(split.shadow_pivot, 0.25, 0.60))
        hp = float(np.clip(split.highlight_pivot, 0.58, 0.90))

        # Smooth shadow mask (active through shadows up to sp, tapering gracefully near pure black)
        w_sh = np.clip((sp - Lc) / max(sp, 1e-4), 0.0, 1.0)
        w_sh = (w_sh * w_sh * (3.0 - 2.0 * w_sh)) * np.clip(Lc / 0.05, 0.0, 1.0)

        # Smooth highlight mask (tapers gently at pure white to avoid clipped white cast)
        w_hi = np.clip((Lc - hp) / max(1.0 - hp, 1e-4), 0.0, 1.0)
        w_hi = (w_hi * w_hi * (3.0 - 2.0 * w_hi)) * np.clip((1.0 - Lc) / 0.04, 0.0, 1.0)

        # Smooth midtone bell
        w_mid = np.exp(-0.5 * ((Lc - 0.52) / 0.20) ** 2)

        ok_new[..., 1] = (
            ok_new[..., 1]
            + w_sh * split.shadow_ab[0]
            + w_mid * split.midtone_ab[0]
            + w_hi * split.highlight_ab[0]
        )
        ok_new[..., 2] = (
            ok_new[..., 2]
            + w_sh * split.shadow_ab[1]
            + w_mid * split.midtone_ab[1]
            + w_hi * split.highlight_ab[1]
        )

    return oklab_to_linear_srgb(ok_new)


def apply_look(
    rgb_srgb: np.ndarray,
    look: LookSpec,
    *,
    input_space: ColorSpaceSpec | str = SRGB_SPEC,
) -> np.ndarray:
    """Evaluate a continuous LookSpec on an array of shape (..., 3) in [0, 1]."""
    validate_color_space_compatibility(look.input_space, input_space)

    x = np.asarray(rgb_srgb, dtype=np.float64)
    if x.shape[-1] != 3:
        raise ValueError(f"Expected last dimension 3 (RGB), got shape {x.shape}")

    if look.is_identity():
        return np.clip(x, 0.0, 1.0).copy()

    # Decode sRGB -> Linear sRGB
    rgb_lin = srgb_to_linear(np.clip(x, 0.0, 1.0))

    # 1. White balance linear gains
    wb = np.asarray(look.wb_gains, dtype=np.float64)
    if not np.allclose(wb, 1.0):
        rgb_lin = rgb_lin * wb

    # 2. 3x3 cross-channel spectral / dye coupler response matrix
    M = np.asarray(look.color_matrix, dtype=np.float64)
    if not np.allclose(M, np.eye(3)):
        rgb_lin = np.einsum("...j,ij->...i", rgb_lin, M)

    # 3. 1D filmic H&D characteristic curve (per-channel & global tone)
    rgb_lin = _apply_tone_1d_linear(rgb_lin, look.tone)

    # 4. Perceptual OKLab/OKLCh selective hue/saturation, split-tone, monochrome
    rgb_lin = _apply_selective_and_split_oklab(
        rgb_lin, look.selective, look.split_tone, look.monochrome
    )

    # 5. Smooth perceptual gamut mapping into [0, 1]^3 linear sRGB
    rgb_lin = smooth_gamut_map_linear(rgb_lin, preserve_hue=True, knee=look.gamut_knee)

    # 6. Encode Linear sRGB -> Display sRGB
    out_srgb = linear_to_srgb(rgb_lin)

    # 7. Optional 1D sRGB shaper curve (e.g., fitted residual tone curve)
    if look.tone.custom_shaper_points:
        out_srgb = _apply_custom_shaper_srgb(out_srgb, look.tone.custom_shaper_points)

    return np.clip(out_srgb, 0.0, 1.0)


def apply_look_image(img_uint8: np.ndarray, look: LookSpec) -> np.ndarray:
    """Apply continuous LookSpec directly to an HxWx3 uint8 sRGB image."""
    arr = np.asarray(img_uint8, dtype=np.float64) / 255.0
    out = apply_look(arr, look)
    return np.rint(np.clip(out, 0.0, 1.0) * 255.0).astype(np.uint8)


def sample_lut3d(look: LookSpec, size: int = 33) -> np.ndarray:
    """Sample the continuous LookSpec on an (size, size, size, 3) lattice.

    Returns array indexed as table[b, g, r, c] (standard .cube R-fastest traversal when
    flattened in C order: B outer, G middle, R inner).
    """
    if size < 2 or size > 256:
        raise ValueError(f"LUT size must be in [2, 256], got {size}")
    axis = np.linspace(0.0, 1.0, size, dtype=np.float64)
    # Meshgrid with indexing='ij' on (B, G, R) so table[b, g, r] corresponds to RGB=(axis[r], axis[g], axis[b])
    bb, gg, rr = np.meshgrid(axis, axis, axis, indexing="ij")
    grid_rgb = np.stack([rr, gg, bb], axis=-1)
    return apply_look(grid_rgb, look)
