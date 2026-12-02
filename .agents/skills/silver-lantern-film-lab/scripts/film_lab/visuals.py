"""Darkroom visual deliverables: comparisons, contact sheets, chart transforms, tone curves, color distributions, and reports.

Uses Pillow exclusively for rendering so graphics work identically on Windows, macOS, and Linux/WSL
without matplotlib backend or GUI dependencies.
"""

from __future__ import annotations

from pathlib import Path
from typing import Dict, List, Optional, Tuple, Any
import math
import numpy as np
from PIL import Image, ImageDraw, ImageFont

from .colorspace import (
    srgb_to_linear,
    linear_srgb_to_oklab,
    oklab_to_oklch,
    srgb_to_lab,
    delta_e_ciede2000,
)
from .pipeline import LookSpec, apply_look
from .lut_io import CubeLUT, apply_lut_tetrahedral
from .charts import (
    COLORCHECKER_24_PATCHES,
    colorchecker_patch_array,
    generate_stress_sweep_image,
)
from .analyze import load_image_rgb_uint8, save_image_rgb_uint8


# Darkroom palette (charcoal matte paper aesthetic)
BG_DARK = (22, 22, 24)
PANEL_BG = (30, 31, 34)
GRID_COLOR = (58, 60, 66)
TEXT_MAIN = (236, 232, 224)
TEXT_MUTED = (166, 162, 154)
ACCENT_AMBER = (219, 168, 92)


def _load_font(size: int) -> ImageFont.ImageFont | ImageFont.FreeTypeFont:
    candidates = [
        "C:/Windows/Fonts/segoeui.ttf",
        "C:/Windows/Fonts/arial.ttf",
        "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf",
    ]
    for path in candidates:
        if Path(path).is_file():
            try:
                return ImageFont.truetype(path, size=size)
            except OSError:
                pass
    return ImageFont.load_default()


def _apply_lut_u8(img_u8: np.ndarray, lut: CubeLUT) -> np.ndarray:
    arr = np.asarray(img_u8, dtype=np.float64) / 255.0
    out = apply_lut_tetrahedral(arr, lut)
    return np.rint(np.clip(out, 0.0, 1.0) * 255.0).astype(np.uint8)


def render_before_after_comparison(
    original_u8: np.ndarray,
    graded_u8: np.ndarray,
    out_path: str | Path,
    *,
    title: str,
    left_label: str = "ORIGINAL (sRGB)",
    right_label: str = "GRADED",
    max_panel_width: int = 800,
) -> Path:
    """Create a darkroom-framed side-by-side Original vs Graded comparison photograph."""
    im_l = Image.fromarray(original_u8, mode="RGB")
    im_r = Image.fromarray(graded_u8, mode="RGB")
    if im_l.width > max_panel_width:
        scale = max_panel_width / im_l.width
        new_sz = (max_panel_width, max(1, int(round(im_l.height * scale))))
        im_l = im_l.resize(new_sz, Image.Resampling.LANCZOS)
        im_r = im_r.resize(new_sz, Image.Resampling.LANCZOS)

    pad = 24
    gutter = 16
    header_h = 56
    footer_h = 34
    cw = pad * 2 + im_l.width * 2 + gutter
    ch = header_h + im_l.height + footer_h + pad

    canvas = Image.new("RGB", (cw, ch), BG_DARK)
    draw = ImageDraw.Draw(canvas)
    f_title = _load_font(20)
    f_sub = _load_font(13)

    draw.text((pad, 16), title, fill=TEXT_MAIN, font=f_title)
    canvas.paste(im_l, (pad, header_h))
    canvas.paste(im_r, (pad + im_l.width + gutter, header_h))

    draw.text((pad, header_h + im_l.height + 10), left_label, fill=TEXT_MUTED, font=f_sub)
    draw.text(
        (pad + im_l.width + gutter, header_h + im_l.height + 10),
        right_label,
        fill=ACCENT_AMBER,
        font=f_sub,
    )

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out, quality=93, subsampling=0) if out.suffix.lower() in (".jpg", ".jpeg") else canvas.save(out)
    return out


def render_contact_sheet(
    pairs: List[Tuple[str, np.ndarray, np.ndarray]],
    out_path: str | Path,
    *,
    title: str,
    thumb_width: int = 440,
) -> Path:
    """Create a multi-photo darkroom contact sheet showing Original -> Graded rows."""
    if not pairs:
        raise ValueError("Contact sheet requires at least one image pair.")

    rows_rendered: List[Tuple[str, Image.Image, Image.Image]] = []
    max_h = 0
    for label, orig_u8, grad_u8 in pairs:
        im_o = Image.fromarray(orig_u8, mode="RGB")
        im_g = Image.fromarray(grad_u8, mode="RGB")
        scale = thumb_width / max(im_o.width, 1)
        th = max(1, int(round(im_o.height * scale)))
        im_o = im_o.resize((thumb_width, th), Image.Resampling.LANCZOS)
        im_g = im_g.resize((thumb_width, th), Image.Resampling.LANCZOS)
        rows_rendered.append((label, im_o, im_g))
        max_h = max(max_h, th)

    pad = 24
    gutter = 14
    row_gap = 28
    header_h = 60
    caption_h = 22

    cw = pad * 2 + thumb_width * 2 + gutter
    ch = header_h + sum(im_o.height + caption_h + row_gap for _, im_o, _ in rows_rendered) + pad

    canvas = Image.new("RGB", (cw, ch), BG_DARK)
    draw = ImageDraw.Draw(canvas)
    f_title = _load_font(20)
    f_sub = _load_font(13)

    draw.text((pad, 18), f"{title} — Contact Sheet", fill=TEXT_MAIN, font=f_title)
    y = header_h
    for label, im_o, im_g in rows_rendered:
        draw.text((pad, y), f"{label}  |  Original", fill=TEXT_MUTED, font=f_sub)
        draw.text((pad + thumb_width + gutter, y), f"{label}  |  Graded", fill=ACCENT_AMBER, font=f_sub)
        y += caption_h
        canvas.paste(im_o, (pad, y))
        canvas.paste(im_g, (pad + thumb_width + gutter, y))
        y += im_o.height + row_gap

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out, quality=92, subsampling=0) if out.suffix.lower() in (".jpg", ".jpeg") else canvas.save(out)
    return out


def render_color_chart_comparison(
    lut: CubeLUT,
    out_path: str | Path,
    *,
    title: str,
) -> Tuple[Path, Dict[str, Any]]:
    """Render 24-patch diagonal split comparison + continuous hue/neutral/skin stress sweep."""
    patches_orig = colorchecker_patch_array()
    patches_grad = apply_lut_tetrahedral(patches_orig, lut)
    de = delta_e_ciede2000(srgb_to_lab(patches_orig), srgb_to_lab(patches_grad))

    # Build diagonal-split 24-patch panel
    ps = 104
    gutter = 14
    cols, rows = 6, 4
    grid_w = cols * ps + (cols + 1) * gutter
    grid_h = rows * ps + (rows + 1) * gutter

    sweep_orig = generate_stress_sweep_image(width=grid_w, height=220)
    sweep_grad = _apply_lut_u8(sweep_orig, lut)

    pad = 24
    header_h = 58
    sec_gap = 28
    cw = grid_w + pad * 2
    ch = header_h + grid_h + sec_gap + 24 + sweep_orig.shape[0] + 18 + 24 + sweep_grad.shape[0] + pad

    canvas = Image.new("RGB", (cw, ch), BG_DARK)
    draw = ImageDraw.Draw(canvas)
    f_title = _load_font(20)
    f_sub = _load_font(13)
    f_tiny = _load_font(11)

    draw.text((pad, 16), f"{title} — Color Chart & Stress Sweep", fill=TEXT_MAIN, font=f_title)
    draw.text(
        (pad, 40),
        "24-Patch ColorChecker (top-left: Original sRGB, bottom-right: Graded via 33^3 tetrahedral LUT)",
        fill=TEXT_MUTED,
        font=f_sub,
    )

    y0 = header_h
    draw.rectangle([pad, y0, pad + grid_w, y0 + grid_h], fill=PANEL_BG)

    patch_metrics: List[Dict[str, Any]] = []
    for idx, (pname, _) in enumerate(COLORCHECKER_24_PATCHES):
        r_idx = idx // cols
        c_idx = idx % cols
        px = pad + gutter + c_idx * (ps + gutter)
        py = y0 + gutter + r_idx * (ps + gutter)
        c_orig = tuple(int(round(v * 255)) for v in patches_orig[idx])
        c_grad = tuple(int(round(v * 255)) for v in np.clip(patches_grad[idx], 0.0, 1.0))

        # Top-left triangle = original, bottom-right triangle = graded
        draw.polygon([(px, py), (px + ps, py), (px, py + ps)], fill=c_orig)
        draw.polygon([(px + ps, py), (px + ps, py + ps), (px, py + ps)], fill=c_grad)
        draw.rectangle([px, py, px + ps, py + ps], outline=(16, 16, 18), width=1)
        # Subtle patch label + ΔE readout
        label_col = (240, 240, 240) if (0.299 * c_orig[0] + 0.587 * c_orig[1] + 0.114 * c_orig[2]) < 130 else (20, 20, 22)
        draw.text((px + 5, py + 4), pname[:12], fill=label_col, font=f_tiny)
        grad_luma = 0.299 * c_grad[0] + 0.587 * c_grad[1] + 0.114 * c_grad[2]
        de_col = (245, 240, 232) if grad_luma < 135 else (20, 20, 22)
        draw.text((px + ps - 46, py + ps - 16), f"dE {de[idx]:.1f}", fill=de_col, font=f_tiny)

        patch_metrics.append(
            {
                "patch": pname,
                "orig_srgb": [round(float(v), 4) for v in patches_orig[idx]],
                "graded_srgb": [round(float(v), 4) for v in patches_grad[idx]],
                "delta_e00": round(float(de[idx]), 2),
            }
        )

    y_sw = y0 + grid_h + sec_gap
    draw.text((pad, y_sw), "Synthetic Hue / Neutral / 21-Step Wedge / Skin Ramp — Original", fill=TEXT_MUTED, font=f_sub)
    y_sw += 22
    canvas.paste(Image.fromarray(sweep_orig, mode="RGB"), (pad, y_sw))
    y_sw += sweep_orig.shape[0] + 18
    draw.text((pad, y_sw), "Synthetic Hue / Neutral / 21-Step Wedge / Skin Ramp — Graded", fill=ACCENT_AMBER, font=f_sub)
    y_sw += 22
    canvas.paste(Image.fromarray(sweep_grad, mode="RGB"), (pad, y_sw))

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out)

    summary = {
        "mean_patch_delta_e00": round(float(np.mean(de)), 2),
        "max_patch_delta_e00": round(float(np.max(de)), 2),
        "skin_light_delta_e00": round(float(de[1]), 2),
        "skin_dark_delta_e00": round(float(de[0]), 2),
        "foliage_delta_e00": round(float(de[3]), 2),
        "sky_delta_e00": round(float(de[2]), 2),
        "patches": patch_metrics,
    }
    return out, summary


def render_tone_response_graph(
    lut: CubeLUT,
    out_path: str | Path,
    *,
    title: str,
) -> Path:
    """Plot R, G, B, and Luminance tone response curves across neutral sRGB [0, 1]."""
    w, h = 760, 560
    canvas = Image.new("RGB", (w, h), BG_DARK)
    draw = ImageDraw.Draw(canvas)
    f_title = _load_font(19)
    f_sub = _load_font(13)
    f_tiny = _load_font(11)

    draw.text((28, 18), f"{title} — Neutral Tone Response (sRGB)", fill=TEXT_MAIN, font=f_title)
    draw.text((28, 44), "Red / Green / Blue channels & Rec.709 Luma vs Identity diagonal", fill=TEXT_MUTED, font=f_sub)

    px0, py0, px1, py1 = 76, 82, w - 40, h - 64
    pw, ph = px1 - px0, py1 - py0
    draw.rectangle([px0, py0, px1, py1], fill=PANEL_BG, outline=GRID_COLOR, width=1)

    # Grid lines at 0.0, 0.25, 0.5, 0.75, 1.0
    for frac in (0.0, 0.25, 0.5, 0.75, 1.0):
        gx = int(round(px0 + frac * pw))
        gy = int(round(py1 - frac * ph))
        draw.line([(gx, py0), (gx, py1)], fill=GRID_COLOR, width=1)
        draw.line([(px0, gy), (px1, gy)], fill=GRID_COLOR, width=1)
        draw.text((gx - 12, py1 + 8), f"{frac:.2f}", fill=TEXT_MUTED, font=f_tiny)
        draw.text((px0 - 40, gy - 6), f"{frac:.2f}", fill=TEXT_MUTED, font=f_tiny)

    # Dashed identity diagonal
    for i in range(0, 100, 4):
        t0, t1 = i / 100.0, min(1.0, (i + 2) / 100.0)
        draw.line(
            [
                (px0 + t0 * pw, py1 - t0 * ph),
                (px0 + t1 * pw, py1 - t1 * ph),
            ],
            fill=(115, 118, 126),
            width=1,
        )

    xs = np.linspace(0.0, 1.0, 256)
    ramp = np.stack([xs, xs, xs], axis=-1)
    out_rgb = apply_lut_tetrahedral(ramp, lut)
    out_luma = 0.2126729 * out_rgb[:, 0] + 0.7151522 * out_rgb[:, 1] + 0.0721750 * out_rgb[:, 2]

    def draw_curve(ys: np.ndarray, color: Tuple[int, int, int], width: int = 2) -> None:
        pts = [(px0 + float(x) * pw, py1 - float(np.clip(y, 0.0, 1.0)) * ph) for x, y in zip(xs, ys)]
        draw.line(pts, fill=color, width=width)

    draw_curve(out_rgb[:, 0], (228, 92, 86), width=2)
    draw_curve(out_rgb[:, 1], (104, 198, 122), width=2)
    draw_curve(out_rgb[:, 2], (96, 152, 232), width=2)
    draw_curve(out_luma, (242, 238, 228), width=3)

    # Legend & endpoint readout
    lx, ly = px0 + 16, py0 + 14
    for lbl, col in (
        ("Luma", (242, 238, 228)),
        ("Red", (228, 92, 86)),
        ("Green", (104, 198, 122)),
        ("Blue", (96, 152, 232)),
        ("Identity", (115, 118, 126)),
    ):
        draw.line([(lx, ly + 7), (lx + 18, ly + 7)], fill=col, width=3)
        draw.text((lx + 24, ly), lbl, fill=TEXT_MAIN, font=f_tiny)
        ly += 18

    bf = float(out_luma[0])
    mid = float(out_luma[128])
    wc = float(out_luma[-1])
    draw.text(
        (px0, h - 30),
        f"Black floor: {bf:.3f}   |   Mid-grey (0.50 -> {mid:.3f})   |   White ceiling: {wc:.3f}",
        fill=ACCENT_AMBER,
        font=f_sub,
    )

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out)
    return out


def render_color_distribution_graph(
    lut: CubeLUT,
    out_path: str | Path,
    *,
    title: str,
    sample_image_u8: Optional[np.ndarray] = None,
) -> Path:
    """Render OKLab a*-b* vectorscope & luminance-vs-chroma distribution comparing Original vs Graded."""
    w, h = 920, 480
    canvas = Image.new("RGB", (w, h), BG_DARK)
    draw = ImageDraw.Draw(canvas)
    f_title = _load_font(19)
    f_sub = _load_font(13)
    f_tiny = _load_font(11)

    draw.text((28, 16), f"{title} — Color Distribution & Vectorscope (OKLab)", fill=TEXT_MAIN, font=f_title)

    # Left panel: OKLab a*-b* vectorscope (colored hue shifts of ColorChecker + sample pixels)
    vx0, vy0, v_size = 36, 72, 370
    vcx, vcy = vx0 + v_size // 2, vy0 + v_size // 2
    vrad = v_size // 2 - 18
    draw.rectangle([vx0, vy0, vx0 + v_size, vy0 + v_size], fill=PANEL_BG, outline=GRID_COLOR, width=1)
    draw.text((vx0, vy0 - 20), "OKLab a*/b* Vectorscope (Arrows: Original -> Graded)", fill=TEXT_MUTED, font=f_tiny)

    # Concentric chroma rings (C = 0.1, 0.2, 0.3)
    max_ab = 0.30
    for c_ring in (0.10, 0.20, 0.28):
        rr = int(round((c_ring / max_ab) * vrad))
        draw.ellipse([vcx - rr, vcy - rr, vcx + rr, vcy + rr], outline=GRID_COLOR, width=1)
    draw.line([(vx0 + 10, vcy), (vx0 + v_size - 10, vcy)], fill=GRID_COLOR, width=1)
    draw.line([(vcx, vy0 + 10), (vcx, vy0 + v_size - 10)], fill=GRID_COLOR, width=1)
    draw.text((vx0 + v_size - 32, vcy - 14), "+a*", fill=TEXT_MUTED, font=f_tiny)
    draw.text((vcx + 6, vy0 + 6), "+b*", fill=TEXT_MUTED, font=f_tiny)

    # Plot sample photo cloud if available
    if sample_image_u8 is not None:
        arr = np.asarray(sample_image_u8, dtype=np.float64) / 255.0
        # Stride subsample ~1600 pixels
        step = max(1, int(math.sqrt(arr.shape[0] * arr.shape[1] / 1600)))
        sub = arr[::step, ::step].reshape(-1, 3)
        sub_g = apply_lut_tetrahedral(sub, lut)
        ok_o = linear_srgb_to_oklab(srgb_to_linear(sub))
        ok_g = linear_srgb_to_oklab(srgb_to_linear(sub_g))
        for a_v, b_v in ok_o[:, 1:3]:
            px = int(round(vcx + (a_v / max_ab) * vrad))
            py = int(round(vcy - (b_v / max_ab) * vrad))
            if vx0 + 2 < px < vx0 + v_size - 2 and vy0 + 2 < py < vy0 + v_size - 2:
                canvas.putpixel((px, py), (90, 95, 108))
        for (a_v, b_v), rgb_v in zip(ok_g[:, 1:3], np.clip(sub_g, 0.0, 1.0)):
            px = int(round(vcx + (a_v / max_ab) * vrad))
            py = int(round(vcy - (b_v / max_ab) * vrad))
            if vx0 + 2 < px < vx0 + v_size - 2 and vy0 + 2 < py < vy0 + v_size - 2:
                col = tuple(int(round(max(c, 0.18) * 255)) for c in rgb_v)
                canvas.putpixel((px, py), col)
    else:
        sub = None
        sub_g = None

    # Overlay 24 ColorChecker vectors (clear shift arrows)
    p_orig = colorchecker_patch_array()
    p_grad = apply_lut_tetrahedral(p_orig, lut)
    ok_po = linear_srgb_to_oklab(srgb_to_linear(p_orig))
    ok_pg = linear_srgb_to_oklab(srgb_to_linear(p_grad))
    for i in range(len(p_orig)):
        x0 = vcx + (float(ok_po[i, 1]) / max_ab) * vrad
        y0 = vcy - (float(ok_po[i, 2]) / max_ab) * vrad
        x1 = vcx + (float(ok_pg[i, 1]) / max_ab) * vrad
        y1 = vcy - (float(ok_pg[i, 2]) / max_ab) * vrad
        col_g = tuple(int(round(v * 255)) for v in np.clip(p_grad[i], 0.0, 1.0))
        draw.line([(x0, y0), (x1, y1)], fill=(215, 210, 200), width=1)
        draw.ellipse([x0 - 3, y0 - 3, x0 + 3, y0 + 3], outline=(160, 160, 165), width=1)
        draw.ellipse([x1 - 4, y1 - 4, x1 + 4, y1 + 4], fill=col_g, outline=(245, 245, 245), width=1)

    # Right panel: Luminance vs Chroma curve (mean chroma by OKLab L bin)
    rx0, ry0, rx1, ry1 = vx0 + v_size + 52, 72, w - 32, 72 + v_size
    rw, rh = rx1 - rx0, ry1 - ry0
    draw.rectangle([rx0, ry0, rx1, ry1], fill=PANEL_BG, outline=GRID_COLOR, width=1)
    draw.text((rx0, ry0 - 20), "Chroma vs Luminance Profile (Solid: Graded, Dashed: Original)", fill=TEXT_MUTED, font=f_tiny)

    for frac in (0.0, 0.25, 0.5, 0.75, 1.0):
        gx = int(round(rx0 + frac * rw))
        gy = int(round(ry1 - frac * rh))
        draw.line([(gx, ry0), (gx, ry1)], fill=GRID_COLOR, width=1)
        draw.line([(rx0, gy), (rx1, gy)], fill=GRID_COLOR, width=1)
        draw.text((gx - 10, ry1 + 8), f"{frac:.2f}", fill=TEXT_MUTED, font=f_tiny)

    # Evaluate a uniform chromatic grid across luminance L in [0.05 .. 0.95] to show LUT chroma shaping cleanly
    # (or sample image if supplied)
    if sub is not None and sub_g is not None:
        lch_o = oklab_to_oklch(linear_srgb_to_oklab(srgb_to_linear(sub)))
        lch_g = oklab_to_oklch(linear_srgb_to_oklab(srgb_to_linear(sub_g)))
    else:
        # Synthetic uniform cube sample
        ax = np.linspace(0.05, 0.95, 12)
        rr, gg, bb = np.meshgrid(ax, ax, ax, indexing="ij")
        cube_pts = np.stack([rr, gg, bb], axis=-1).reshape(-1, 3)
        cube_g = apply_lut_tetrahedral(cube_pts, lut)
        lch_o = oklab_to_oklch(linear_srgb_to_oklab(srgb_to_linear(cube_pts)))
        lch_g = oklab_to_oklch(linear_srgb_to_oklab(srgb_to_linear(cube_g)))

    bins = np.linspace(0.05, 0.95, 19)
    centers = 0.5 * (bins[:-1] + bins[1:])
    pts_o_raw, pts_g_raw = [], []
    all_c_vals = []
    for c_x, b0, b1 in zip(centers, bins[:-1], bins[1:]):
        mo = (lch_o[:, 0] >= b0) & (lch_o[:, 0] < b1)
        mg = (lch_g[:, 0] >= b0) & (lch_g[:, 0] < b1)
        if np.sum(mo) >= 5:
            val = float(np.mean(lch_o[mo, 1]))
            pts_o_raw.append((float(c_x), val))
            all_c_vals.append(val)
        if np.sum(mg) >= 5:
            val = float(np.mean(lch_g[mg, 1]))
            pts_g_raw.append((float(c_x), val))
            all_c_vals.append(val)

    max_c = max(max(all_c_vals, default=0.15), 0.16) * 1.15
    if len(pts_o_raw) >= 2:
        pts_o = [(rx0 + x * rw, ry1 - (y / max_c) * rh) for x, y in pts_o_raw]
        draw.line(pts_o, fill=(135, 140, 152), width=2)
    if len(pts_g_raw) >= 2:
        pts_g = [(rx0 + x * rw, ry1 - (y / max_c) * rh) for x, y in pts_g_raw]
        draw.line(pts_g, fill=ACCENT_AMBER, width=3)

    draw.text((rx0 + 14, ry0 + 14), "Original mean OKLCh Chroma", fill=(165, 170, 182), font=f_tiny)
    draw.text((rx0 + 14, ry0 + 32), "Graded mean OKLCh Chroma", fill=ACCENT_AMBER, font=f_tiny)
    draw.text((rx0, ry1 + 26), "OKLab Lightness (Shadows -> Midtones -> Highlights)", fill=TEXT_MUTED, font=f_tiny)

    out = Path(out_path)
    out.parent.mkdir(parents=True, exist_ok=True)
    canvas.save(out)
    return out


def generate_visual_deliverables(
    look: LookSpec,
    lut33: CubeLUT,
    out_dir: str | Path,
    *,
    source_photo_paths: Optional[List[str | Path]] = None,
    bundle_info: Optional[Dict[str, Any]] = None,
    optimization_summary: Optional[Dict[str, Any]] = None,
) -> Dict[str, Any]:
    """Generate the complete darkroom visual deliverables suite and concise REPORT.md."""
    vdir = Path(out_dir)
    vis_dir = vdir / "visuals"
    vis_dir.mkdir(parents=True, exist_ok=True)

    deliverables: Dict[str, Any] = {"comparisons": []}
    contact_pairs: List[Tuple[str, np.ndarray, np.ndarray]] = []
    first_photo_u8: Optional[np.ndarray] = None

    for photo_path in source_photo_paths or []:
        p = Path(photo_path)
        if not p.is_file():
            continue
        orig_u8 = load_image_rgb_uint8(p, max_dim=1400)
        grad_u8 = _apply_lut_u8(orig_u8, lut33)
        if first_photo_u8 is None:
            first_photo_u8 = orig_u8
        comp_path = render_before_after_comparison(
            orig_u8,
            grad_u8,
            vis_dir / f"compare_{p.stem}.jpg",
            title=f"{look.name} — {p.stem}",
            right_label=f"{look.name} (33^3 Tetrahedral LUT)",
        )
        deliverables["comparisons"].append(str(comp_path))
        contact_pairs.append((p.stem, orig_u8, grad_u8))

    if contact_pairs:
        cs_path = render_contact_sheet(contact_pairs, vis_dir / "contact_sheet.jpg", title=look.name)
        deliverables["contact_sheet"] = str(cs_path)

    chart_path, chart_summary = render_color_chart_comparison(
        lut33, vis_dir / "color_chart_comparison.png", title=look.name
    )
    deliverables["color_chart"] = str(chart_path)
    deliverables["chart_summary"] = chart_summary

    tone_path = render_tone_response_graph(lut33, vis_dir / "tone_response_curves.png", title=look.name)
    deliverables["tone_response"] = str(tone_path)

    dist_path = render_color_distribution_graph(
        lut33,
        vis_dir / "color_distribution.png",
        title=look.name,
        sample_image_u8=first_photo_u8,
    )
    deliverables["color_distribution"] = str(dist_path)

    # Write concise, colorist-first REPORT.md with full technical dossier below
    report_path = vdir / "REPORT.md"
    report_md = _format_validation_report(
        look=look,
        deliverables=deliverables,
        bundle_info=bundle_info or {},
        optimization_summary=optimization_summary,
    )
    report_path.write_text(report_md, encoding="utf-8", newline="\n")
    deliverables["report"] = str(report_path)
    return deliverables


def _format_validation_report(
    *,
    look: LookSpec,
    deliverables: Dict[str, Any],
    bundle_info: Dict[str, Any],
    optimization_summary: Optional[Dict[str, Any]],
) -> str:
    sp = look.spatial
    sl3d_reports = bundle_info.get("sl3d_reports", {})
    lut_health = bundle_info.get("lut_health", {})
    h33 = lut_health.get("cube_33", {})
    cs = deliverables.get("chart_summary", {})

    lines = [
        f"# {look.name} — Darkroom Development Sheet (v{look.version})",
        "",
        f"> **Mood & Character:** {look.mood}",
        "",
        "## Colorist's Notes",
        "",
        look.description,
        "",
        f"- **Intended Look / Emulsion:** {look.intended_stock_or_look or look.description}",
        f"- **Recommended Exposure & White Balance:** `{look.recommended_exposure_ev:+.2f} EV`, `{look.recommended_wb_kelvin} K`",
        f"- **Approximation Confidence:** {look.approximation_confidence}",
        f"- **Version History:** `v{look.version}` ({look.change_summary})",
        "",
        "## Visual Proofs",
        "",
    ]

    if deliverables.get("contact_sheet"):
        lines.append(f"- **Contact Sheet:** `{Path(deliverables['contact_sheet']).name}`")
    for cp in deliverables.get("comparisons", []):
        lines.append(f"- **Before / After Comparison:** `{Path(cp).name}`")
    lines.extend(
        [
            f"- **Color Chart & Stress Sweep:** `{Path(deliverables['color_chart']).name}` "
            f"(24-patch mean dE00: `{cs.get('mean_patch_delta_e00', 'n/a')}`, "
            f"light skin dE00: `{cs.get('skin_light_delta_e00', 'n/a')}`, "
            f"foliage dE00: `{cs.get('foliage_delta_e00', 'n/a')}`)",
            f"- **Tone Response Curves:** `{Path(deliverables['tone_response']).name}`",
            f"- **Color Distribution & OKLab Vectorscope:** `{Path(deliverables['color_distribution']).name}`",
            "",
            "## Spatial Darkroom Recipe (Separate from LUT)",
            "",
            "A 3D LUT only shapes per-pixel color and tone. To complete the physical emulsion texture, pair the LUT with the exported Silver Lantern `.film` spatial companion recipe:",
            "",
            f"- **Film Grain:** intensity `{sp.grain_intensity:.2f}`, size `{sp.grain_size:.2f}` — {sp.exposure_dependent_grain}",
            f"- **Halation:** intensity `{sp.halation_intensity:.2f}`, radius `{sp.halation_radius:.1f} px`",
            f"- **Bloom:** `{sp.bloom:.2f}`",
            f"- **Noise Reduction:** chroma NR `{sp.chroma_nr:.2f}`, luma NR `{sp.luma_nr:.2f}`",
        ]
    )
    if sp.notes:
        lines.append(f"- **Emulsion Spatial Note:** {sp.notes}")

    lines.extend(
        [
            "",
            "## Technical Validation & Silver Lantern Export",
            "",
            f"- **Color Space Contract:** `{look.input_space.name}` ({look.input_space.transfer}, {look.input_space.white_point}) -> `{look.output_space.name}`",
            f"- **33³ Lattice Health:** `{'PASS' if h33.get('healthy') else 'CHECK WARNINGS'}` "
            f"(monotonic neutral: `{h33.get('monotonic_neutral_luma')}`, "
            f"max local slope: `{h33.get('max_local_slope_ratio', 0.0):.2f}x`, "
            f"max 2nd diff: `{h33.get('max_second_diff', 0.0):.4f}`, "
            f"out-of-gamut entries: `{h33.get('out_of_gamut_low_count', 0) + h33.get('out_of_gamut_high_count', 0)}`)",
        ]
    )

    if sl3d_reports:
        lines.append("")
        lines.append("### Silver Lantern SL3D Binary Footprint & 8-Bit Quantization Report")
        lines.append("")
        lines.append("| Resolution | File Size | Table RAM | Lattice RMS (sRGB) | Mean dE00 vs Float | Max dE00 vs Float |")
        lines.append("| --- | ---: | ---: | ---: | ---: | ---: |")
        for key, qr in sorted(sl3d_reports.items()):
            lines.append(
                f"| `{qr['size']}³` | `{qr['total_file_bytes']:,} B` | `{qr['ram_table_bytes']:,} B` | "
                f"`{qr['lattice_rms_error_srgb']:.5f}` | `{qr['lattice_mean_delta_e00']:.3f}` | `{qr['lattice_max_delta_e00']:.3f}` |"
            )
        lines.append("")
        lines.append(
            "> **Platform Compatibility Note:** `.sl3d` binary layout is verified against host `engine/src/lut3d.c` "
            "(B-fastest index `(r*N*N + g*N + b)*3`). EOS 30D hardware compatibility is **not** claimed until "
            "the camera's memory budget and LUT rendering path are verified on real hardware."
        )

    if optimization_summary:
        lines.extend(["", "### Optimization & Evaluation Summary", ""])
        for k, v in optimization_summary.items():
            if not isinstance(v, (dict, list)):
                lines.append(f"- **{k}:** `{v}`")

    if look.known_limitations:
        lines.extend(["", "## Known Limitations & Assumptions", ""])
        for lim in look.known_limitations:
            lines.append(f"- {lim}")
        for asm in look.processing_assumptions:
            lines.append(f"- *Assumption:* {asm}")

    if look.research_sources:
        lines.extend(["", "## Research Sources", ""])
        for src in look.research_sources:
            lines.append(f"- {src}")

    lines.append("")
    return "\n".join(lines)
