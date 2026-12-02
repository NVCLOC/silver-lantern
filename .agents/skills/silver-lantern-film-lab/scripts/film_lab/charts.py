"""Synthetic colorimetric & tonal stress charts (never AI-generated photographs).

Provides:
1. Classic 24-patch ColorChecker-inspired sRGB chart (standard Macbeth/ColorChecker sRGB reference values).
2. Continuous perceptual hue-chroma sweep + 21-step neutral wedge + skin-tone & highlight-shoulder ramp
   for diagnosing banding, gamut boundary kinks, and tonal monotonicity.
"""

from __future__ import annotations

from typing import List, Tuple
import numpy as np


# Standard 24-patch ColorChecker sRGB reference values (D65, 8-bit 0..255)
COLORCHECKER_24_PATCHES: List[Tuple[str, Tuple[int, int, int]]] = [
    # Row 1: natural tones & foliage
    ("Dark Skin", (115, 82, 68)),
    ("Light Skin", (194, 150, 130)),
    ("Blue Sky", (98, 122, 157)),
    ("Foliage", (87, 108, 67)),
    ("Blue Flower", (133, 128, 177)),
    ("Bluish Green", (103, 189, 170)),
    # Row 2: chromatic accents
    ("Orange", (214, 126, 44)),
    ("Purplish Blue", (80, 91, 166)),
    ("Moderate Red", (193, 90, 99)),
    ("Purple", (94, 60, 108)),
    ("Yellow Green", (157, 188, 64)),
    ("Orange Yellow", (224, 163, 46)),
    # Row 3: primaries & secondaries
    ("Blue", (56, 61, 150)),
    ("Green", (70, 148, 73)),
    ("Red", (175, 54, 60)),
    ("Yellow", (231, 199, 31)),
    ("Magenta", (187, 86, 149)),
    ("Cyan", (8, 133, 161)),
    # Row 4: 6-step neutral grey ramp
    ("White 9.5", (243, 243, 242)),
    ("Neutral 8", (200, 200, 200)),
    ("Neutral 6.5", (160, 160, 160)),
    ("Neutral 5", (122, 122, 121)),
    ("Neutral 3.5", (85, 85, 85)),
    ("Black 2", (52, 52, 52)),
]


def colorchecker_patch_array() -> np.ndarray:
    """Return shape (24, 3) float64 sRGB [0, 1] array of the 24 synthetic test patches."""
    return np.array([rgb for _, rgb in COLORCHECKER_24_PATCHES], dtype=np.float64) / 255.0


def generate_colorchecker_image(patch_size: int = 84, gutter: int = 12) -> np.ndarray:
    """Render a clean 6x4 ColorChecker-style synthetic sRGB chart (uint8 HxWx3)."""
    cols, rows = 6, 4
    w = cols * patch_size + (cols + 1) * gutter
    h = rows * patch_size + (rows + 1) * gutter
    img = np.full((h, w, 3), 26, dtype=np.uint8)
    for idx, (_, rgb) in enumerate(COLORCHECKER_24_PATCHES):
        r_idx = idx // cols
        c_idx = idx % cols
        y0 = gutter + r_idx * (patch_size + gutter)
        x0 = gutter + c_idx * (patch_size + gutter)
        img[y0 : y0 + patch_size, x0 : x0 + patch_size] = np.array(rgb, dtype=np.uint8)
    return img


def generate_stress_sweep_image(width: int = 720, height: int = 360) -> np.ndarray:
    """Generate a continuous diagnostic sweep chart (uint8 HxWx3) to reveal banding & gamut kinks.

    Bands top-to-bottom:
      1. Smooth 360-deg HSV hue-by-value sweep (tests hue rotations & gamut boundaries)
      2. Continuous neutral grey ramp 0..1 (tests monotonicity, banding, tint casts)
      3. 21-step discrete neutral exposure wedge (tests shadow toe & highlight shoulder)
      4. Warm-to-cool skin-tone luminance gradient (tests portrait highlight roll-off)
    """
    img = np.zeros((height, width, 3), dtype=np.float64)
    b1 = int(height * 0.44)
    b2 = int(height * 0.62)
    b3 = int(height * 0.80)

    # Band 1: smooth HSV hue across X, luminance/sat sweep across Y
    xs = np.linspace(0.0, 1.0, width, endpoint=False)
    ys = np.linspace(0.0, 1.0, b1)
    H = xs[None, :] * 6.0
    # Top half: high sat dark->bright; bottom half: bright->pastel
    V = np.where(ys[:, None] < 0.65, 0.15 + (ys[:, None] / 0.65) * 0.85, 1.0)
    S = np.where(ys[:, None] < 0.65, 0.88, 0.88 * (1.0 - (ys[:, None] - 0.65) / 0.35 * 0.72))

    C = V * S
    X = C * (1.0 - np.abs((H % 2.0) - 1.0))
    m = V - C
    hi = np.floor(H).astype(np.int64) % 6
    r = np.select([hi == 0, hi == 1, hi == 2, hi == 3, hi == 4, hi == 5], [C, X, 0, 0, X, C]) + m
    g = np.select([hi == 0, hi == 1, hi == 2, hi == 3, hi == 4, hi == 5], [X, C, C, X, 0, 0]) + m
    b = np.select([hi == 0, hi == 1, hi == 2, hi == 3, hi == 4, hi == 5], [0, 0, X, C, C, X]) + m
    img[:b1] = np.stack([r, g, b], axis=-1)

    # Band 2: continuous neutral grey ramp
    ramp = np.linspace(0.0, 1.0, width)[None, :, None]
    img[b1:b2] = np.broadcast_to(ramp, (b2 - b1, width, 3))

    # Band 3: 21-step discrete wedge
    steps = np.floor(np.linspace(0.0, 20.999, width)) / 20.0
    img[b2:b3] = np.broadcast_to(steps[None, :, None], (b3 - b2, width, 3))

    # Band 4: skin-tone highlight & shadow luminance ramp
    t = np.linspace(0.08, 0.96, width)
    skin_base = np.array([0.85, 0.63, 0.50], dtype=np.float64)
    # Blend toward near-white at top end so highlight roll-off on skin is immediately visible
    hi_blend = np.clip((t - 0.72) / 0.24, 0.0, 1.0)[:, None]
    skin_row = (t[:, None] * skin_base[None, :] / 0.78) * (1.0 - hi_blend) + (
        t[:, None] * np.array([[1.0, 0.96, 0.92]])
    ) * hi_blend
    img[b3:] = np.broadcast_to(np.clip(skin_row, 0.0, 1.0)[None, :, :], (height - b3, width, 3))

    return np.rint(np.clip(img, 0.0, 1.0) * 255.0).astype(np.uint8)
