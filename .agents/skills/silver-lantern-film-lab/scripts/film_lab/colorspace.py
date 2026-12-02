"""Color space conversions, perceptual metrics (CIEDE2000, OKLab), and smooth gamut mapping.

All conversions operate on NumPy float64 arrays of shape (..., 3) unless otherwise noted.
Default creative LUT domain is explicitly sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).
"""

from __future__ import annotations

from dataclasses import dataclass, asdict
from typing import Tuple, Dict, Any
import numpy as np


@dataclass(frozen=True)
class ColorSpaceSpec:
    """Explicit color-space, transfer-function, white-point, and domain contract."""

    name: str
    primaries: str
    transfer: str
    white_point: str = "D65"
    domain_min: Tuple[float, float, float] = (0.0, 0.0, 0.0)
    domain_max: Tuple[float, float, float] = (1.0, 1.0, 1.0)
    is_log_encoded: bool = False
    is_scene_referred: bool = False

    def to_dict(self) -> Dict[str, Any]:
        return asdict(self)


SRGB_SPEC = ColorSpaceSpec(
    name="sRGB",
    primaries="ITU-R BT.709 / sRGB",
    transfer="IEC 61966-2-1 sRGB EOTF/OETF",
    white_point="D65",
    domain_min=(0.0, 0.0, 0.0),
    domain_max=(1.0, 1.0, 1.0),
    is_log_encoded=False,
    is_scene_referred=False,
)

LINEAR_SRGB_SPEC = ColorSpaceSpec(
    name="Linear sRGB",
    primaries="ITU-R BT.709 / sRGB",
    transfer="Linear",
    white_point="D65",
    domain_min=(0.0, 0.0, 0.0),
    domain_max=(1.0, 1.0, 1.0),
    is_log_encoded=False,
    is_scene_referred=True,
)

LOG_COLOR_SPACE_MARKERS = (
    "logc",
    "slog",
    "s-log",
    "clog",
    "c-log",
    "vlog",
    "v-log",
    "f-log",
    "flog",
    "acescct",
    "acescc",
    "redlog",
    "davinci intermediate",
    "bmdfilm",
    "arri log",
    "cineon",
)


def is_log_space_name(name: str) -> bool:
    low = (name or "").strip().lower()
    return any(marker in low for marker in LOG_COLOR_SPACE_MARKERS)


def validate_color_space_compatibility(
    lut_input: ColorSpaceSpec | str,
    image_space: ColorSpaceSpec | str,
    *,
    allow_mismatch: bool = False,
) -> None:
    """Guard against silently applying a cinema log LUT to display sRGB photographs (or vice versa)."""

    lut_name = lut_input.name if isinstance(lut_input, ColorSpaceSpec) else str(lut_input)
    img_name = image_space.name if isinstance(image_space, ColorSpaceSpec) else str(image_space)
    lut_log = lut_input.is_log_encoded if isinstance(lut_input, ColorSpaceSpec) else is_log_space_name(lut_name)
    img_log = image_space.is_log_encoded if isinstance(image_space, ColorSpaceSpec) else is_log_space_name(img_name)

    if lut_log != img_log and not allow_mismatch:
        raise ValueError(
            f"Color space transfer mismatch: LUT expects '{lut_name}' (log={lut_log}) "
            f"but image is '{img_name}' (log={img_log}). Cinema log LUTs must not be "
            f"applied directly to sRGB photographs without an explicit Color Space Transform."
        )

    lut_lin = (not lut_log) and ("linear" in lut_name.lower())
    img_lin = (not img_log) and ("linear" in img_name.lower())
    if lut_lin != img_lin and not allow_mismatch:
        raise ValueError(
            f"Transfer function mismatch: LUT expects '{lut_name}' (linear={lut_lin}) "
            f"but image is '{img_name}' (linear={img_lin}). Convert explicitly before applying."
        )


# ---------------------------------------------------------------------------
# sRGB <-> Linear sRGB (IEC 61966-2-1, extended symmetrically for safety)
# ---------------------------------------------------------------------------

def srgb_to_linear(rgb: np.ndarray) -> np.ndarray:
    """Decode sRGB [0, 1] (or extended range) to linear light."""
    x = np.asarray(rgb, dtype=np.float64)
    sign = np.sign(x)
    ax = np.abs(x)
    lin = np.where(ax <= 0.04045, ax / 12.92, np.power((ax + 0.055) / 1.055, 2.4))
    return sign * lin


def linear_to_srgb(rgb: np.ndarray) -> np.ndarray:
    """Encode linear light [0, 1] (or extended range) to sRGB."""
    x = np.asarray(rgb, dtype=np.float64)
    sign = np.sign(x)
    ax = np.abs(x)
    enc = np.where(ax <= 0.0031308, ax * 12.92, 1.055 * np.power(np.maximum(ax, 0.0), 1.0 / 2.4) - 0.055)
    return sign * enc


# ---------------------------------------------------------------------------
# Linear sRGB <-> CIE XYZ (D65, IEC 61966-2-1 standard matrix)
# ---------------------------------------------------------------------------

_M_SRGB_TO_XYZ = np.array(
    [
        [0.4124564, 0.3575761, 0.1804375],
        [0.2126729, 0.7151522, 0.0721750],
        [0.0193339, 0.1191920, 0.9503041],
    ],
    dtype=np.float64,
)

_M_XYZ_TO_SRGB = np.linalg.inv(_M_SRGB_TO_XYZ)
_D65_WHITE = np.array([0.95047, 1.00000, 1.08883], dtype=np.float64)


def linear_srgb_to_xyz(rgb_lin: np.ndarray) -> np.ndarray:
    x = np.asarray(rgb_lin, dtype=np.float64)
    return np.einsum("...j,ij->...i", x, _M_SRGB_TO_XYZ)


def xyz_to_linear_srgb(xyz: np.ndarray) -> np.ndarray:
    x = np.asarray(xyz, dtype=np.float64)
    return np.einsum("...j,ij->...i", x, _M_XYZ_TO_SRGB)


def linear_luma(rgb_lin: np.ndarray) -> np.ndarray:
    """Rec.709 / sRGB linear luminance Y."""
    x = np.asarray(rgb_lin, dtype=np.float64)
    return 0.2126729 * x[..., 0] + 0.7151522 * x[..., 1] + 0.0721750 * x[..., 2]


# ---------------------------------------------------------------------------
# CIE Lab (D65) & CIEDE2000 (Sharma, Wu, Dalal 2005)
# ---------------------------------------------------------------------------

_LAB_EPS = 216.0 / 24389.0  # (6/29)^3
_LAB_KAPPA = 24389.0 / 27.0


def xyz_to_lab(xyz: np.ndarray) -> np.ndarray:
    xyz_n = np.asarray(xyz, dtype=np.float64) / _D65_WHITE
    f = np.where(xyz_n > _LAB_EPS, np.cbrt(np.maximum(xyz_n, 0.0)), (_LAB_KAPPA * xyz_n + 16.0) / 116.0)
    L = 116.0 * f[..., 1] - 16.0
    a = 500.0 * (f[..., 0] - f[..., 1])
    b = 200.0 * (f[..., 1] - f[..., 2])
    return np.stack([L, a, b], axis=-1)


def lab_to_xyz(lab: np.ndarray) -> np.ndarray:
    lab = np.asarray(lab, dtype=np.float64)
    fy = (lab[..., 0] + 16.0) / 116.0
    fx = fy + lab[..., 1] / 500.0
    fz = fy - lab[..., 2] / 200.0

    xr = np.where(fx ** 3 > _LAB_EPS, fx ** 3, (116.0 * fx - 16.0) / _LAB_KAPPA)
    yr = np.where(lab[..., 0] > _LAB_KAPPA * _LAB_EPS, ((lab[..., 0] + 16.0) / 116.0) ** 3, lab[..., 0] / _LAB_KAPPA)
    zr = np.where(fz ** 3 > _LAB_EPS, fz ** 3, (116.0 * fz - 16.0) / _LAB_KAPPA)
    return np.stack([xr, yr, zr], axis=-1) * _D65_WHITE


def srgb_to_lab(rgb: np.ndarray) -> np.ndarray:
    return xyz_to_lab(linear_srgb_to_xyz(srgb_to_linear(rgb)))


def lab_to_srgb(lab: np.ndarray) -> np.ndarray:
    return linear_to_srgb(xyz_to_linear_srgb(lab_to_xyz(lab)))


def delta_e_ciede2000(lab1: np.ndarray, lab2: np.ndarray, kL: float = 1.0, kC: float = 1.0, kH: float = 1.0) -> np.ndarray:
    """Vectorized CIEDE2000 color difference (Sharma, Wu, Dalal 2005)."""
    lab1 = np.asarray(lab1, dtype=np.float64)
    lab2 = np.asarray(lab2, dtype=np.float64)

    L1, a1, b1 = lab1[..., 0], lab1[..., 1], lab1[..., 2]
    L2, a2, b2 = lab2[..., 0], lab2[..., 1], lab2[..., 2]

    C1 = np.hypot(a1, b1)
    C2 = np.hypot(a2, b2)
    C_bar = 0.5 * (C1 + C2)

    C_bar7 = C_bar ** 7
    G = 0.5 * (1.0 - np.sqrt(C_bar7 / (C_bar7 + 25.0 ** 7)))

    a1p = (1.0 + G) * a1
    a2p = (1.0 + G) * a2
    C1p = np.hypot(a1p, b1)
    C2p = np.hypot(a2p, b2)

    h1p = np.degrees(np.arctan2(b1, a1p)) % 360.0
    h2p = np.degrees(np.arctan2(b2, a2p)) % 360.0
    h1p = np.where((C1p == 0.0), 0.0, h1p)
    h2p = np.where((C2p == 0.0), 0.0, h2p)

    dLp = L2 - L1
    dCp = C2p - C1p

    C_prod = C1p * C2p
    dh = h2p - h1p
    dhp = np.where(
        C_prod == 0.0,
        0.0,
        np.where(np.abs(dh) <= 180.0, dh, np.where(dh > 180.0, dh - 360.0, dh + 360.0)),
    )
    dHp = 2.0 * np.sqrt(np.maximum(C_prod, 0.0)) * np.sin(np.radians(0.5 * dhp))

    L_bar_p = 0.5 * (L1 + L2)
    C_bar_p = 0.5 * (C1p + C2p)

    h_sum = h1p + h2p
    h_diff = np.abs(h1p - h2p)
    h_bar_p = np.where(
        C_prod == 0.0,
        h_sum,
        np.where(
            h_diff <= 180.0,
            0.5 * h_sum,
            np.where(h_sum < 360.0, 0.5 * (h_sum + 360.0), 0.5 * (h_sum - 360.0)),
        ),
    )

    T = (
        1.0
        - 0.17 * np.cos(np.radians(h_bar_p - 30.0))
        + 0.24 * np.cos(np.radians(2.0 * h_bar_p))
        + 0.32 * np.cos(np.radians(3.0 * h_bar_p + 6.0))
        - 0.20 * np.cos(np.radians(4.0 * h_bar_p - 63.0))
    )

    d_theta = 30.0 * np.exp(-(((h_bar_p - 275.0) / 25.0) ** 2))
    C_bar_p7 = C_bar_p ** 7
    R_C = 2.0 * np.sqrt(C_bar_p7 / (C_bar_p7 + 25.0 ** 7))

    L_term = (L_bar_p - 50.0) ** 2
    S_L = 1.0 + (0.015 * L_term) / np.sqrt(20.0 + L_term)
    S_C = 1.0 + 0.045 * C_bar_p
    S_H = 1.0 + 0.015 * C_bar_p * T
    R_T = -np.sin(np.radians(2.0 * d_theta)) * R_C

    tL = dLp / (kL * S_L)
    tC = dCp / (kC * S_C)
    tH = dHp / (kH * S_H)
    return np.sqrt(np.maximum(tL * tL + tC * tC + tH * tH + R_T * tC * tH, 0.0))


# ---------------------------------------------------------------------------
# OKLab / OKLCh (Björn Ottosson, 2020) — perceptual hue-uniform editing space
# ---------------------------------------------------------------------------

_M_LIN_SRGB_TO_LMS = np.array(
    [
        [0.4122214708, 0.5363325363, 0.0514459929],
        [0.2119034982, 0.6806995451, 0.1073969566],
        [0.0883024619, 0.2817188376, 0.6299787005],
    ],
    dtype=np.float64,
)

_M_LMS_TO_OKLAB = np.array(
    [
        [0.2104542553, 0.7936177850, -0.0040720468],
        [1.9779984951, -2.4285922050, 0.4505937099],
        [0.0259040371, 0.7827717662, -0.8086757660],
    ],
    dtype=np.float64,
)

_M_OKLAB_TO_LMS = np.linalg.inv(_M_LMS_TO_OKLAB)
_M_LMS_TO_LIN_SRGB = np.linalg.inv(_M_LIN_SRGB_TO_LMS)


def linear_srgb_to_oklab(rgb_lin: np.ndarray) -> np.ndarray:
    x = np.asarray(rgb_lin, dtype=np.float64)
    lms = np.einsum("...j,ij->...i", x, _M_LIN_SRGB_TO_LMS)
    lms_c = np.cbrt(lms)
    return np.einsum("...j,ij->...i", lms_c, _M_LMS_TO_OKLAB)


def oklab_to_linear_srgb(oklab: np.ndarray) -> np.ndarray:
    x = np.asarray(oklab, dtype=np.float64)
    lms_c = np.einsum("...j,ij->...i", x, _M_OKLAB_TO_LMS)
    lms = lms_c ** 3
    return np.einsum("...j,ij->...i", lms, _M_LMS_TO_LIN_SRGB)


def oklab_to_oklch(oklab: np.ndarray) -> np.ndarray:
    x = np.asarray(oklab, dtype=np.float64)
    L = x[..., 0]
    C = np.hypot(x[..., 1], x[..., 2])
    h = np.degrees(np.arctan2(x[..., 2], x[..., 1])) % 360.0
    return np.stack([L, C, h], axis=-1)


def oklch_to_oklab(oklch: np.ndarray) -> np.ndarray:
    x = np.asarray(oklch, dtype=np.float64)
    L = x[..., 0]
    C = np.maximum(x[..., 1], 0.0)
    hr = np.radians(x[..., 2])
    a = C * np.cos(hr)
    b = C * np.sin(hr)
    return np.stack([L, a, b], axis=-1)


def srgb_to_oklch(rgb: np.ndarray) -> np.ndarray:
    return oklab_to_oklch(linear_srgb_to_oklab(srgb_to_linear(rgb)))


def oklch_to_srgb(oklch: np.ndarray) -> np.ndarray:
    return linear_to_srgb(oklab_to_linear_srgb(oklch_to_oklab(oklch)))


# ---------------------------------------------------------------------------
# Smooth Perceptual Gamut Mapping (Linear sRGB [0, 1])
# ---------------------------------------------------------------------------

def _soft_rolloff_01(x: np.ndarray, knee: float = 0.04) -> np.ndarray:
    """C1-smooth compression of small excursions outside [0, 1] without hard kinks."""
    # Upper soft knee: maps [1-knee, inf) smoothly into [1-knee, 1)
    y = np.asarray(x, dtype=np.float64)
    if knee <= 0.0:
        return np.clip(y, 0.0, 1.0)
    hi = 1.0 - knee
    y_hi = np.where(y > hi, hi + knee * np.tanh((y - hi) / knee), y)
    # Lower soft knee: maps (-inf, knee] smoothly into [0, knee]
    y_lo = np.where(y_hi < knee, knee - knee * np.tanh((knee - y_hi) / knee), y_hi)
    return np.clip(y_lo, 0.0, 1.0)


def smooth_gamut_map_linear(
    rgb_lin: np.ndarray,
    *,
    preserve_hue: bool = True,
    knee: float = 0.025,
) -> np.ndarray:
    """Map out-of-gamut linear sRGB values smoothly into [0, 1]^3 while preserving luminance and hue.

    1. Softly compress luminance into [0, 1].
    2. For any channel outside [0, 1], smoothly compress chroma toward the achromatic
       axis (constant Y) using an analytical bound plus C1 hyperbolic roll-off, avoiding
       abrupt hue shifts or banding near the sRGB cube boundary.
    """
    rgb = np.asarray(rgb_lin, dtype=np.float64)
    if not preserve_hue:
        return _soft_rolloff_01(rgb, knee=knee)

    Y = linear_luma(rgb)
    # Soft-compress luminance smoothly into [0, 1] with a wider highlight shoulder
    # so bright chromatic colors (e.g. bright yellow) never hit a 1 - Y == 0 cliff
    y_knee = max(knee * 3.0, 0.06)
    y_hi = 1.0 - y_knee
    Y_clamped = np.where(
        Y < 0.0,
        0.0,
        np.where(Y > y_hi, y_hi + y_knee * np.tanh((Y - y_hi) / y_knee), Y),
    )
    Y_clamped = np.clip(Y_clamped, 0.0, 1.0)
    Y_exp = Y_clamped[..., None]

    # Shift rgb so its luminance equals Y_clamped
    delta = rgb - Y[..., None]

    # Compute required chroma compression ratio r smoothly (r <= 1 means strictly in gamut).
    # No discontinuous boolean cliff at Y=0 or Y=1.
    eps = 1e-9
    pos_lim = np.maximum(1.0 - Y_exp, 1e-4)
    neg_lim = np.maximum(Y_exp, 1e-4)
    r_pos = np.maximum(delta, 0.0) / pos_lim
    r_neg = np.maximum(-delta, 0.0) / neg_lim
    r = np.maximum(np.max(r_pos, axis=-1), np.max(r_neg, axis=-1))

    # Smooth C1 shoulder starting at r0 = 1 - sw so gamut boundary is approached seamlessly
    sw = max(knee * 4.0, 0.08)
    r0 = max(0.5, 1.0 - sw)
    r_mapped = np.where(
        r <= r0,
        r,
        r0 + (1.0 - r0) * np.tanh((r - r0) / (1.0 - r0)),
    )
    scale = np.where(r > eps, r_mapped / np.maximum(r, eps), 1.0)
    scale = np.clip(scale, 0.0, 1.0)

    out = Y_exp + delta * scale[..., None]
    return np.clip(out, 0.0, 1.0)
