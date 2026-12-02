"""Evidence-based film stock catalog, natural-language look synthesis, and conversational refinement."""

from __future__ import annotations

from typing import Dict, List, Optional, Tuple
import re

from .pipeline import (
    LookSpec,
    ToneCurveSpec,
    SelectiveColorSpec,
    SplitToneSpec,
    MonochromeSpec,
    SpatialFilmSpec,
)


def _slugify(text: str) -> str:
    s = re.sub(r"[^a-z0-9]+", "-", text.lower()).strip("-")
    return s[:48] or "custom-look"


# ---------------------------------------------------------------------------
# Evidence-Based Film Stock Catalog
# ---------------------------------------------------------------------------

def _build_stock_catalog() -> Dict[str, LookSpec]:
    stocks: Dict[str, LookSpec] = {}

    stocks["portra-400"] = LookSpec(
        name="Kodak Portra 400",
        slug="portra-400",
        category="film_stock",
        intended_stock_or_look="Kodak Professional Portra 400 (2010+ current generation, C-41 color negative, ISO 400)",
        description=(
            "Warm, luminous daylight portrait negative with forgiving highlight roll-off, "
            "gentle low-mid contrast, natural peaches-and-cream skin reproduction, and slightly "
            "subdued cool-olive greens."
        ),
        mood=(
            "Sunlit, effortless, and organic—soft open shadows, creamy highlights that resist "
            "harsh clipping, and flattering skin warmth without heavy orange cast."
        ),
        wb_gains=(1.03, 1.00, 0.985),
        color_matrix=(
            (1.035, -0.025, -0.010),
            (-0.015, 1.030, -0.015),
            (-0.008, -0.028, 1.036),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.05,
            contrast=0.92,
            pivot=0.18,
            black_lift=0.018,
            shadow_toe=0.18,
            highlight_rolloff=0.68,
            white_ceiling=0.988,
            channel_gamma=(0.985, 1.00, 1.015),
            channel_lift=(0.002, 0.001, 0.003),
            channel_gain=(1.015, 1.00, 0.98),
        ),
        selective=SelectiveColorSpec(
            global_saturation=0.96,
            vibrance=0.06,
            hue_shift_deg={
                "red": 4.0,       # Subtle warmth toward coral-red
                "orange": 2.0,    # Natural skin clarity
                "yellow": -6.0,   # Golden rather than lemon yellow
                "green": 8.0,     # Slight shift toward natural sage/olive-teal
                "cyan": -6.0,     # Soft sky cyan
                "blue": -4.0,     # Gentle pastel sky blue
            },
            hue_saturation={
                "red": 0.96,
                "orange": 0.95,
                "yellow": 0.92,
                "green": 0.86,
                "cyan": 0.92,
                "blue": 0.94,
            },
            hue_lightness={
                "orange": 0.015,  # Luminous skin tones
                "yellow": 0.010,
                "blue": -0.010,
            },
            shadow_saturation=0.88,
            midtone_saturation=0.98,
            highlight_saturation=0.84,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.003, -0.004),     # Subtle cool-neutral open shadows
            midtone_ab=(0.003, 0.005),      # Gentle creamy warmth
            highlight_ab=(0.002, 0.008),    # Soft warm highlight roll-off
            shadow_pivot=0.56,
            highlight_pivot=0.70,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.16,
            grain_size=1.08,
            exposure_dependent_grain="Fine T-Grain structure peaking softly in midtones; clean shadows when metered +0.5 to +1 EV.",
            halation_intensity=0.08,
            halation_radius=2.8,
            bloom=0.04,
            chroma_nr=0.12,
            luma_nr=0.06,
            notes="Portra 400 has an intact anti-halation layer; halation is subtle and mainly visible on extreme speculars.",
        ),
        processing_assumptions=[
            "Input and output are display-referred sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).",
            "Models a balanced Frontier/Noritsu-inspired neutral-warm print scan rather than an uninverted orange mask.",
            "C-41 negative latitude is approximated within display sRGB dynamic range; true +4 stop overexposure latitude requires RAW headroom.",
        ],
        research_sources=[
            "Kodak Publication E-4050: KODAK PROFESSIONAL PORTRA 400 Film Technical Data (sensitometric H&D curves, spectral sensitivity, diffuse RMS granularity 5).",
            "Comparative C-41 sensitometry & neutral Frontier/Noritsu scanning analyses separating emulsion traits from scanner profiles.",
        ],
        approximation_confidence="medium-high (emulsion-informed approximation; not a densitometric lab print calibration for a specific camera sensor)",
        known_limitations=[
            "3D LUT operates in display sRGB [0,1] and cannot recreate full analog +3/+4 EV overexposure highlight retention without scene-referred RAW input.",
            "Scanner choice (Fuji Frontier vs Noritsu HS-1800) shifts Portra 400's shadows between cool-cyan and warm-neutral; this LUT targets a balanced middle ground.",
            "T-Grain texture and subtle highlight bloom must be applied via the accompanying Silver Lantern .film spatial recipe.",
        ],
        recommended_exposure_ev=0.33,
        recommended_wb_kelvin=5600,
    )

    stocks["ektar-100"] = LookSpec(
        name="Kodak Ektar 100",
        slug="ektar-100",
        category="film_stock",
        intended_stock_or_look="Kodak Professional Ektar 100 (C-41 color negative, ISO 100)",
        description=(
            "Ultra-fine-grain, punchy color negative with vivid reds, deep cobalt blues, "
            "crisp contrast, and cool-cyan shadow undertones."
        ),
        mood=(
            "Crisp, sun-drenched, and travel-poster vivid—rich primary separation with "
            "deep architectural contrast and clean, tight shadows."
        ),
        wb_gains=(1.02, 1.00, 1.01),
        color_matrix=(
            (1.10, -0.06, -0.04),
            (-0.04, 1.08, -0.04),
            (-0.02, -0.05, 1.07),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.0,
            contrast=1.14,
            pivot=0.18,
            black_lift=0.004,
            shadow_toe=-0.04,
            highlight_rolloff=0.45,
            white_ceiling=0.995,
            channel_gamma=(1.02, 1.00, 1.03),
            channel_lift=(0.0, 0.001, 0.003),
            channel_gain=(1.02, 1.00, 0.99),
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.18,
            vibrance=0.10,
            hue_shift_deg={
                "red": -3.0,      # Deep crimson-scarlet punch
                "orange": -4.0,   # Iconic Ektar reddish warmth (watch skin tones!)
                "yellow": -3.0,
                "green": 5.0,     # Deep emerald greens
                "cyan": -5.0,     # Rich cyan-blue water/sky
                "blue": -6.0,     # Deep cobalt skies
            },
            hue_saturation={
                "red": 1.16,
                "orange": 1.08,
                "yellow": 1.08,
                "green": 1.06,
                "cyan": 1.12,
                "blue": 1.16,
            },
            hue_lightness={
                "red": -0.015,
                "blue": -0.025,
            },
            shadow_saturation=0.95,
            midtone_saturation=1.12,
            highlight_saturation=0.92,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.006, -0.009),     # Signature cool-cyan Ektar shadow cast
            midtone_ab=(0.003, 0.002),
            highlight_ab=(0.003, 0.004),    # Clean bright warm highlights
            shadow_pivot=0.45,
            highlight_pivot=0.72,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.08,
            grain_size=1.0,
            exposure_dependent_grain="Extremely fine Vision-derived emulsion grain (RMS granularity ~3); barely perceptible in well-exposed frames.",
            halation_intensity=0.06,
            halation_radius=2.2,
            bloom=0.02,
            chroma_nr=0.08,
            luma_nr=0.04,
            notes="Ektar 100 is celebrated for slide-like sharpness and minimal grain.",
        ),
        research_sources=[
            "Kodak Publication E-4046: KODAK PROFESSIONAL EKTAR 100 Film Technical Data.",
            "C-41 high-saturation emulsion spectral dye-density comparisons.",
        ],
        approximation_confidence="medium-high (emulsion-informed approximation)",
        known_limitations=[
            "Like real Ektar 100, warm skin tones under tungsten/golden light can skew reddish-magenta; cool white balance slightly for portraits.",
            "Saturated reds and blues approach sRGB gamut limits; smooth gamut mapping prevents hard clipping.",
        ],
        recommended_exposure_ev=0.0,
        recommended_wb_kelvin=5500,
    )

    stocks["gold-200"] = LookSpec(
        name="Kodak Gold 200",
        slug="gold-200",
        category="film_stock",
        intended_stock_or_look="Kodak Gold 200 (GB 200, C-41 consumer color negative, ISO 200)",
        description=(
            "Nostalgic warm golden-amber consumer negative with rich sunlit yellows, "
            "pleasant mid-contrast, slightly earthy greens, and cozy sunlit highlights."
        ),
        mood=(
            "Late-afternoon nostalgia—golden sunlight, warm family-album hues, honeyed "
            "highlights, and friendly, approachable contrast."
        ),
        wb_gains=(1.06, 1.01, 0.94),
        color_matrix=(
            (1.06, -0.03, -0.03),
            (-0.01, 1.03, -0.02),
            (-0.02, -0.03, 1.05),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.03,
            contrast=1.03,
            pivot=0.18,
            black_lift=0.015,
            shadow_toe=0.12,
            highlight_rolloff=0.58,
            white_ceiling=0.985,
            channel_gamma=(0.98, 1.00, 1.04),
            channel_lift=(0.002, 0.001, 0.000),
            channel_gain=(1.03, 1.01, 0.96),
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.06,
            vibrance=0.08,
            hue_shift_deg={
                "red": 5.0,
                "orange": 3.0,
                "yellow": -9.0,   # Warm honey-gold yellows
                "green": -6.0,    # Earthy warm foliage greens
                "cyan": -8.0,     # Nostalgic turquoise-tinted sky cyan
                "blue": -5.0,
            },
            hue_saturation={
                "red": 1.06,
                "orange": 1.08,
                "yellow": 1.12,
                "green": 0.90,
                "cyan": 0.92,
                "blue": 0.95,
            },
            shadow_saturation=0.90,
            midtone_saturation=1.06,
            highlight_saturation=0.88,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.002, -0.003),
            midtone_ab=(0.004, 0.011),      # Golden-hour warmth in midtones
            highlight_ab=(0.004, 0.014),    # Honeyed warm highlights
            shadow_pivot=0.32,
            highlight_pivot=0.70,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.20,
            grain_size=1.15,
            exposure_dependent_grain="Noticeable organic consumer-film grain in shadows and midtones.",
            halation_intensity=0.10,
            halation_radius=3.0,
            bloom=0.05,
            chroma_nr=0.14,
            luma_nr=0.08,
        ),
        research_sources=[
            "Kodak Publication E-7022: KODAK GOLD 200 Film Technical Data.",
            "Comparative daylight C-41 consumer film reviews and neutral scans.",
        ],
        approximation_confidence="medium-high (emulsion-informed approximation)",
        known_limitations=[
            "Under cool overcast light, Gold 200's warm bias can feel slightly amber-green in shadows; adjust camera WB +200K/-200K to taste.",
        ],
        recommended_exposure_ev=0.25,
        recommended_wb_kelvin=5600,
    )

    stocks["vision3-500t"] = LookSpec(
        name="Kodak Vision3 500T (Print-Adapted sRGB)",
        slug="vision3-500t",
        category="film_stock",
        intended_stock_or_look="Kodak VISION3 500T Color Negative Film 5219 (ECN-2 tungsten cinema negative, adapted to display sRGB print look)",
        description=(
            "Tungsten-balanced (3200K) motion-picture negative with cool cyan-blue shadows, "
            "restrained highlight density, subtle emerald greens, and cinematic skin separation."
        ),
        mood=(
            "Nocturnal cinema—cool sapphire shadows under streetlights, glowing tungsten "
            "practicals with creamy roll-off, and understated theatrical contrast."
        ),
        wb_gains=(0.91, 0.99, 1.11),
        color_matrix=(
            (1.06, -0.04, -0.02),
            (-0.02, 1.05, -0.03),
            (-0.02, -0.04, 1.06),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.0,
            contrast=0.98,
            pivot=0.18,
            black_lift=0.020,
            shadow_toe=0.16,
            highlight_rolloff=0.74,
            white_ceiling=0.982,
            channel_gamma=(0.98, 1.00, 0.99),
            channel_lift=(0.000, 0.002, 0.005),
            channel_gain=(1.02, 1.00, 0.99),
        ),
        selective=SelectiveColorSpec(
            global_saturation=0.95,
            vibrance=0.04,
            hue_shift_deg={
                "red": 4.0,
                "orange": -2.0,
                "yellow": -8.0,   # Warm sodium/tungsten practical glow
                "green": 12.0,    # Cinematic cool emerald-teal greens
                "cyan": -8.0,     # Deep cinema cyan
                "blue": -4.0,
            },
            hue_saturation={
                "red": 1.02,
                "orange": 0.96,
                "yellow": 0.94,
                "green": 0.85,
                "cyan": 1.05,
                "blue": 1.04,
            },
            shadow_saturation=0.86,
            midtone_saturation=0.96,
            highlight_saturation=0.82,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.009, -0.014),     # Cool cyan-teal cinema shadows
            midtone_ab=(0.000, -0.002),
            highlight_ab=(0.004, 0.009),    # Warm tungsten highlight roll-off
            shadow_pivot=0.36,
            highlight_pivot=0.72,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.22,
            grain_size=1.18,
            exposure_dependent_grain="Fine cinema T-Grain structure; gentle shadow texture at 500 ASA, coarser when pushed +1/+2 stops.",
            halation_intensity=0.12,
            halation_radius=3.2,
            bloom=0.07,
            chroma_nr=0.16,
            luma_nr=0.09,
            notes="Native 5219 retains its carbon remjet backing, so halation is much more restrained than CineStill 800T.",
        ),
        processing_assumptions=[
            "Input and output are display-referred sRGB (IEC 61966-2-1, D65, [0.0, 1.0]).",
            "This is NOT a Cineon/log-space DI print LUT; it models a finished 2383-inspired display print look safe for standard sRGB photographs.",
            "Daylight photographs will render deliberately cool unless warmed in-camera (~3200-4000K or 85B-style warming).",
        ],
        research_sources=[
            "Kodak Publication H-1-5219t: KODAK VISION3 500T Color Negative Film 5219 / 7219 Technical Data.",
            "ECN-2 negative-to-2383 print densitometry and tungsten motion-picture colorimetry references.",
        ],
        approximation_confidence="medium (display-referred sRGB print adaptation of an ECN-2 cinema stock)",
        known_limitations=[
            "True Vision3 500T relies on ECN-2 + print stock (e.g., Kodak 2383) or DI colorist grading; this single sRGB LUT approximates a balanced tungsten print aesthetic.",
            "Do NOT apply this sRGB LUT to LogC/S-Log3 footage without first converting to sRGB.",
        ],
        recommended_exposure_ev=0.0,
        recommended_wb_kelvin=3600,
    )

    stocks["pro-400h"] = LookSpec(
        name="Fujifilm Pro 400H",
        slug="pro-400h",
        category="film_stock",
        intended_stock_or_look="Fujifilm PRO 400H (discontinued 2021, C-41 4th-cyan-layer color negative, ISO 400)",
        description=(
            "Airy, luminous pastel negative famed for its 4th cyan-sensitive layer—clean "
            "mint-cool greens, delicate blush skin tones, lifted airy shadows, and soft cerulean skies."
        ),
        mood=(
            "Breezy coastal daylight—ethereal pastel greens, cool mint-tinged shadows, "
            "porcelain skin highlights, and gentle, poetic contrast."
        ),
        wb_gains=(0.985, 1.015, 1.025),
        color_matrix=(
            (1.02, -0.015, -0.005),
            (-0.01, 1.035, -0.025),
            (-0.015, -0.010, 1.025),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.08,
            contrast=0.90,
            pivot=0.18,
            black_lift=0.022,
            shadow_toe=0.22,
            highlight_rolloff=0.70,
            white_ceiling=0.990,
            channel_gamma=(1.00, 0.985, 0.99),
            channel_lift=(0.000, 0.003, 0.003),
            channel_gain=(1.00, 1.01, 1.01),
        ),
        selective=SelectiveColorSpec(
            global_saturation=0.92,
            vibrance=0.07,
            hue_shift_deg={
                "red": 6.0,       # Soft rose-coral reds
                "orange": 4.0,    # Clean porcelain peach skin
                "yellow": 5.0,    # Cooler lemon-cream yellows
                "green": 14.0,    # Signature Fuji mint/sage-cyan foliage
                "cyan": -4.0,
                "blue": -8.0,     # Airy pastel cyan-blue skies
            },
            hue_saturation={
                "red": 0.92,
                "orange": 0.90,
                "yellow": 0.86,
                "green": 0.88,
                "cyan": 0.98,
                "blue": 0.96,
            },
            hue_lightness={
                "orange": 0.018,
                "green": 0.012,
                "cyan": 0.012,
            },
            shadow_saturation=0.85,
            midtone_saturation=0.94,
            highlight_saturation=0.80,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.008, -0.004),     # Cool mint-cyan shadow undertone
            midtone_ab=(-0.002, 0.001),
            highlight_ab=(0.002, 0.003),    # Delicate ivory highlights
            shadow_pivot=0.38,
            highlight_pivot=0.74,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.17,
            grain_size=1.10,
            exposure_dependent_grain="Fine, airy pastel grain; overexposing +1 EV on real stock famously lowers contrast and opens shadow cyan.",
            halation_intensity=0.07,
            halation_radius=2.5,
            bloom=0.05,
            chroma_nr=0.12,
            luma_nr=0.06,
            notes="Discontinued emulsion (2021); look approximates Frontier-scanned daylight overexposed aesthetic.",
        ),
        research_sources=[
            "Fujifilm Data Sheet AF3-0166E: FUJICOLOR PRO 400H (4th Color Layer spectral sensitivity curves & H&D characteristic curves).",
            "Archival Frontier SP-3000 comparison sets of discontinued PRO 400H.",
        ],
        approximation_confidence="medium (discontinued stock; Frontier-style pastel print approximation)",
        known_limitations=[
            "Fujifilm's 4th cyan-sensitive layer responds to narrowband green/cyan wavelengths that a 3-channel sRGB camera cannot physically separate; approximated via OKLCh hue/matrix shaping.",
        ],
        recommended_exposure_ev=0.5,
        recommended_wb_kelvin=5400,
    )

    stocks["velvia-50"] = LookSpec(
        name="Fujifilm Velvia 50",
        slug="velvia-50",
        category="film_stock",
        intended_stock_or_look="Fujifilm Fujichrome Velvia 50 (RVP50, E-6 color reversal slide film, ISO 50)",
        description=(
            "High-contrast, deeply saturated landscape transparency stock with jewel-like "
            "emerald greens, magenta-leaning sunsets, deep inky shadows, and crisp highlight bite."
        ),
        mood=(
            "Dramatic lightbox brilliance—deep velvety blacks, electric botanical greens, "
            "rich twilight magentas, and crisp, unforgiving transparency contrast."
        ),
        wb_gains=(1.02, 0.99, 1.03),
        color_matrix=(
            (1.13, -0.08, -0.05),
            (-0.05, 1.12, -0.07),
            (-0.04, -0.06, 1.10),
        ),
        tone=ToneCurveSpec(
            exposure_ev=-0.04,
            contrast=1.28,
            pivot=0.19,
            black_lift=0.0,
            shadow_toe=-0.16,
            highlight_rolloff=0.22,
            white_ceiling=0.998,
            channel_gamma=(1.03, 1.01, 1.04),
            channel_lift=(0.0, 0.0, 0.0),
            channel_gain=(1.02, 0.99, 1.02),
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.24,
            vibrance=0.12,
            hue_shift_deg={
                "red": -6.0,      # Rich magenta-crimson reds
                "orange": -5.0,   # Fiery sunset oranges
                "yellow": -4.0,
                "green": 7.0,     # Lush deep emerald foliage
                "cyan": 4.0,
                "blue": 6.0,      # Deep indigo-violet slide blues
                "magenta": -6.0,
            },
            hue_saturation={
                "red": 1.18,
                "orange": 1.14,
                "yellow": 1.12,
                "green": 1.22,
                "cyan": 1.14,
                "blue": 1.18,
                "magenta": 1.20,
            },
            hue_lightness={
                "green": -0.015,
                "blue": -0.030,
                "red": -0.015,
            },
            shadow_saturation=1.02,
            midtone_saturation=1.18,
            highlight_saturation=0.92,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(0.004, -0.008),      # Subtle violet-indigo Dmax shadow cast
            midtone_ab=(0.002, 0.000),
            highlight_ab=(0.003, 0.002),    # Faint warm-magenta slide sparkle
            shadow_pivot=0.30,
            highlight_pivot=0.76,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.07,
            grain_size=1.0,
            exposure_dependent_grain="Ultra-fine E-6 reversal grain (RMS granularity 9); razor-sharp micro-contrast.",
            halation_intensity=0.04,
            halation_radius=2.0,
            bloom=0.02,
            chroma_nr=0.06,
            luma_nr=0.03,
            notes="Reversal slide stock: high Dmax (~3.7) and narrow dynamic range compared to C-41 negatives.",
        ),
        research_sources=[
            "Fujifilm Data Sheet AF3-0221E: FUJICHROME Velvia 50 (RVP50) Technical Data (E-6 characteristic curve & spectral dye density).",
        ],
        approximation_confidence="medium-high (E-6 transparency curve & chroma model)",
        known_limitations=[
            "Because E-6 reversal film has narrow latitude, high-contrast digital scenes may crush deep shadows—this is faithful to Velvia 50 but requires careful metering.",
            "Not recommended for human portraits unless a heavily stylized look is desired.",
        ],
        recommended_exposure_ev=-0.25,
        recommended_wb_kelvin=5500,
    )

    stocks["cinestill-800t"] = LookSpec(
        name="CineStill 800T",
        slug="cinestill-800t",
        category="film_stock",
        intended_stock_or_look="CineStill 800Tungsten (remjet-removed Kodak Vision3 500T cross-processed in C-41, ISO 800)",
        description=(
            "Tungsten-balanced neon night stock with electric cyan-teal shadows, punchier "
            "C-41 contrast than native ECN-2 Vision3, glowing amber-red practical highlights, "
            "and signature red halation (applied via spatial recipe)."
        ),
        mood=(
            "Rain-slicked midnight diner—neon cyan shadows, glowing sodium streetlights, "
            "slightly punchy nocturnal contrast, and nostalgic halation aura around bright lights."
        ),
        wb_gains=(0.88, 0.99, 1.16),
        color_matrix=(
            (1.08, -0.05, -0.03),
            (-0.03, 1.06, -0.03),
            (-0.02, -0.05, 1.07),
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.02,
            contrast=1.06,
            pivot=0.18,
            black_lift=0.016,
            shadow_toe=0.14,
            highlight_rolloff=0.64,
            white_ceiling=0.986,
            channel_gamma=(0.96, 1.00, 1.01),
            channel_lift=(0.000, 0.002, 0.006),
            channel_gain=(1.04, 1.00, 0.98),
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.04,
            vibrance=0.08,
            hue_shift_deg={
                "red": 3.0,
                "orange": -5.0,   # Glowing neon orange-red
                "yellow": -10.0,  # Amber streetlight glow
                "green": 15.0,    # Teal-leaning fluorescent greens
                "cyan": -6.0,
                "blue": -5.0,
            },
            hue_saturation={
                "red": 1.12,
                "orange": 1.06,
                "yellow": 0.98,
                "green": 0.88,
                "cyan": 1.10,
                "blue": 1.08,
            },
            shadow_saturation=0.92,
            midtone_saturation=1.04,
            highlight_saturation=0.88,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.011, -0.015),     # Iconic cyan-teal C-41 cross-processed shadows
            midtone_ab=(0.000, -0.003),
            highlight_ab=(0.008, 0.010),    # Subtle warm-red highlight bias
            shadow_pivot=0.48,
            highlight_pivot=0.70,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.26,
            grain_size=1.22,
            exposure_dependent_grain="Medium-coarse 800-speed C-41 grain prominent in underexposed night shadows.",
            halation_intensity=0.45,
            halation_radius=5.2,
            bloom=0.12,
            chroma_nr=0.18,
            luma_nr=0.10,
            notes=(
                "CRITICAL: CineStill 800T's signature crimson-orange halation halo around point "
                "light sources is a spatial optical phenomenon caused by missing remjet backing. "
                "A 3D LUT cannot create spatial halos—pair this LUT with the .film halation recipe."
            ),
        ),
        research_sources=[
            "CineStill 800T product datasheet & Kodak Vision3 500T 5219 sensitometry (C-41 vs ECN-2 contrast shift).",
            "Independent night/tungsten film tests separating color cross-processing from remjet-removal halation.",
        ],
        approximation_confidence="medium-high for color/tone; halation requires spatial Silver Lantern .film pass",
        known_limitations=[
            "The iconic red halation glow around highlights is a spatial effect and CANNOT be represented inside a point-wise 3D LUT—always apply the accompanying .film spatial recipe.",
            "Designed for tungsten/mixed night lighting; daylight scenes will look strongly cool unless an 85B-style warming balance is applied.",
        ],
        recommended_exposure_ev=0.0,
        recommended_wb_kelvin=3400,
    )

    stocks["trix-400"] = LookSpec(
        name="Kodak Tri-X 400",
        slug="trix-400",
        category="film_stock",
        intended_stock_or_look="Kodak Professional Tri-X 400 (400TX, classic cubic-grain panchromatic B&W negative, ISO 400)",
        description=(
            "Classic photojournalistic black-and-white stock with gritty, expressive midtone "
            "contrast, deep charcoal blacks, luminous silver highlights, and slight red-sensitive "
            "panchromatic sky separation."
        ),
        mood=(
            "Timeless street-photography grit—bold shadow anchors, singing silver midtones, "
            "crisp tonal separation, and understated silver-gelatin warmth."
        ),
        tone=ToneCurveSpec(
            exposure_ev=0.0,
            contrast=1.22,
            pivot=0.17,
            black_lift=0.006,
            shadow_toe=-0.06,
            highlight_rolloff=0.55,
            white_ceiling=0.985,
        ),
        monochrome=MonochromeSpec(
            enabled=True,
            # Panchromatic spectral sensitivity weighting (slightly elevated red, restrained blue for dramatic skies)
            channel_weights=(0.30, 0.59, 0.11),
            toning_strength=0.18,
            shadow_tone_ab=(0.001, -0.002),
            highlight_tone_ab=(0.001, 0.005),
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.30,
            grain_size=1.28,
            exposure_dependent_grain="Classic cubic silver-halide grain strongest across mid-greys and upper shadows.",
            halation_intensity=0.05,
            halation_radius=2.5,
            bloom=0.04,
            chroma_nr=0.0,
            luma_nr=0.04,
            notes="Tri-X 400's tactile personality depends heavily on grain clumping; pair with the .film grain recipe.",
        ),
        research_sources=[
            "Kodak Publication F-4017: KODAK PROFESSIONAL TRI-X 400 Film Technical Data (D-76 1:1 characteristic curve & panchromatic spectral sensitivity).",
        ],
        approximation_confidence="high for monochrome tone & panchromatic response; grain requires spatial pass",
        known_limitations=[
            "Developer choice (D-76, Rodinal, HC-110, Diafine) significantly shifts Tri-X toe and acutance; this LUT models standard D-76 (1:1) development.",
        ],
        recommended_exposure_ev=0.0,
        recommended_wb_kelvin=5500,
    )

    stocks["kodachrome-64"] = LookSpec(
        name="Kodachrome 64 (Archival Emulation)",
        slug="kodachrome-64",
        category="film_stock",
        intended_stock_or_look="Kodak Kodachrome 64 (KR, discontinued 2009, K-14 subtractive dye-coupler reversal slide, ISO 64)",
        description=(
            "Archival recreation of the iconic discontinued K-14 slide stock—sculptural contrast, "
            "rich warm reds and ochres, slightly muted earthy greens, deep neutral-slate shadows, "
            "and unmistakable editorial gravitas."
        ),
        mood=(
            "Mid-century National Geographic editorial—deep archival reds, bronze sunlight, "
            "steely cool shadows, and resolute, tactile contrast."
        ),
        wb_gains=(1.03, 1.00, 0.97),
        color_matrix=(
            (1.09, -0.05, -0.04),
            (-0.02, 1.05, -0.03),
            (-0.02, -0.05, 1.07),
        ),
        tone=ToneCurveSpec(
            exposure_ev=-0.03,
            contrast=1.22,
            pivot=0.18,
            black_lift=0.005,
            shadow_toe=-0.10,
            highlight_rolloff=0.38,
            white_ceiling=0.985,
            channel_gamma=(1.00, 1.01, 1.03),
            channel_gain=(1.02, 1.00, 0.97),
        ),
        selective=SelectiveColorSpec(
            global_saturation=1.04,
            vibrance=0.06,
            hue_shift_deg={
                "red": -2.0,      # Deep archival crimson-red
                "orange": -3.0,   # Warm bronze skin & terracotta
                "yellow": -10.0,  # Deep ochre-amber yellows
                "green": -8.0,    # Earthy olive-pine greens (not neon!)
                "cyan": -6.0,     # Slate-steel cyans
                "blue": -3.0,
            },
            hue_saturation={
                "red": 1.18,
                "orange": 1.06,
                "yellow": 1.02,
                "green": 0.82,
                "cyan": 0.90,
                "blue": 0.94,
            },
            hue_lightness={
                "red": -0.018,
                "green": -0.015,
                "blue": -0.022,
            },
            shadow_saturation=0.86,
            midtone_saturation=1.06,
            highlight_saturation=0.86,
        ),
        split_tone=SplitToneSpec(
            shadow_ab=(-0.003, -0.007),     # Cool archival slate shadows
            midtone_ab=(0.003, 0.004),
            highlight_ab=(0.003, 0.008),    # Subtle warm ivory highlight patina
            shadow_pivot=0.32,
            highlight_pivot=0.74,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.10,
            grain_size=1.02,
            exposure_dependent_grain="Very fine, sharp dye-cloud relief grain (no embedded couplers during exposure).",
            halation_intensity=0.05,
            halation_radius=2.0,
            bloom=0.02,
            chroma_nr=0.08,
            luma_nr=0.04,
            notes="Discontinued K-14 process (last lab closed 2010); archival approximation based on published K-14 dye curves and reference scans.",
        ),
        research_sources=[
            "Kodak Publication E-55: KODACHROME 64 Film Technical Data (K-14 characteristic curve & spectral dye curves).",
            "Archival drum-scanned Kodachrome 64 editorial studies.",
        ],
        approximation_confidence="medium (discontinued K-14 process; archival evidence-based approximation)",
        known_limitations=[
            "Because K-14 processing ended in 2010, fresh sensitometric calibration strips cannot be shot; color fidelity relies on archival scans and published Kodak datasheets.",
        ],
        recommended_exposure_ev=-0.2,
        recommended_wb_kelvin=5500,
    )

    return stocks


STOCK_CATALOG: Dict[str, LookSpec] = _build_stock_catalog()

STOCK_ALIASES: Dict[str, str] = {
    "portra": "portra-400",
    "portra 400": "portra-400",
    "kodak portra 400": "portra-400",
    "portra400": "portra-400",
    "ektar": "ektar-100",
    "ektar 100": "ektar-100",
    "kodak ektar 100": "ektar-100",
    "ektar100": "ektar-100",
    "gold": "gold-200",
    "gold 200": "gold-200",
    "kodak gold 200": "gold-200",
    "gold200": "gold-200",
    "vision3": "vision3-500t",
    "vision3 500t": "vision3-500t",
    "kodak vision3 500t": "vision3-500t",
    "5219": "vision3-500t",
    "500t": "vision3-500t",
    "pro 400h": "pro-400h",
    "pro400h": "pro-400h",
    "fuji pro 400h": "pro-400h",
    "fujifilm pro 400h": "pro-400h",
    "400h": "pro-400h",
    "velvia": "velvia-50",
    "velvia 50": "velvia-50",
    "fuji velvia 50": "velvia-50",
    "fujifilm velvia 50": "velvia-50",
    "rvp50": "velvia-50",
    "cinestill": "cinestill-800t",
    "cinestill 800t": "cinestill-800t",
    "800t": "cinestill-800t",
    "tri-x": "trix-400",
    "trix": "trix-400",
    "tri-x 400": "trix-400",
    "kodak tri-x 400": "trix-400",
    "400tx": "trix-400",
    "kodachrome": "kodachrome-64",
    "kodachrome 64": "kodachrome-64",
    "kr64": "kodachrome-64",
}


def list_stocks() -> List[str]:
    return sorted(STOCK_CATALOG.keys())


def get_stock_look(query: str) -> LookSpec:
    """Resolve a film stock name or alias into a cloned LookSpec."""
    key = re.sub(r"\s+", " ", query.strip().lower())
    slug = STOCK_ALIASES.get(key)
    if slug is None:
        norm = _slugify(key)
        if norm in STOCK_CATALOG:
            slug = norm
        else:
            # Fuzzy substring match on catalog keys/names
            for k, spec in STOCK_CATALOG.items():
                if key in k or key in spec.name.lower() or k in norm:
                    slug = k
                    break
    if slug is None or slug not in STOCK_CATALOG:
        avail = ", ".join(list_stocks())
        raise KeyError(f"Unknown film stock {query!r}. Built-in stocks: {avail}")
    return STOCK_CATALOG[slug].clone()


# ---------------------------------------------------------------------------
# Natural-Language Look Creation
# ---------------------------------------------------------------------------

def look_from_description(description: str, name: Optional[str] = None) -> LookSpec:
    """Translate an expressive natural-language creative brief into a measurable LookSpec."""
    desc_clean = description.strip()
    low = desc_clean.lower()

    look = LookSpec(
        name=name or (desc_clean[:42].strip().rstrip(".") or "Custom Film Look"),
        slug=_slugify(name or desc_clean),
        category="natural_language",
        intended_stock_or_look=desc_clean,
        description=f"Custom photographic look interpreted from: {desc_clean}",
        mood="Balanced analog-inspired rendering tailored to the requested palette and tonal character.",
        tone=ToneCurveSpec(
            contrast=1.0,
            black_lift=0.008,
            shadow_toe=0.06,
            highlight_rolloff=0.45,
            white_ceiling=0.992,
        ),
        spatial=SpatialFilmSpec(
            grain_intensity=0.14,
            grain_size=1.08,
            halation_intensity=0.06,
            halation_radius=2.8,
            bloom=0.03,
            chroma_nr=0.10,
            luma_nr=0.05,
        ),
        research_sources=["Interpreted directly from user natural-language creative brief."],
        approximation_confidence="creative-target (user-guided subjective look; iterate visually to dial in exact mood)",
        known_limitations=[
            "Natural-language color adjectives (e.g. 'warm', 'vintage', 'cinematic') admit stylistic range; refine iteratively with visual previews.",
        ],
    )

    mood_notes: List[str] = []

    # --- Monochrome / Black & White ---
    if any(k in low for k in ("black-and-white", "black and white", "b&w", "bw", "monochrome", "noir", "silver gelatin")):
        look.monochrome.enabled = True
        look.monochrome.channel_weights = (0.29, 0.59, 0.12)
        look.tone.contrast = 1.18
        look.tone.highlight_rolloff = 0.52
        look.spatial.grain_intensity = 0.26
        look.spatial.grain_size = 1.22
        mood_notes.append("expressive panchromatic monochrome")
        if any(k in low for k in ("vintage", "sepia", "warm", "classic", "antique")):
            look.monochrome.toning_strength = 0.35
            look.monochrome.shadow_tone_ab = (0.003, 0.006)
            look.monochrome.highlight_tone_ab = (0.004, 0.012)
            look.tone.black_lift = 0.016
            mood_notes.append("warm silver-gelatin print patina")
        elif any(k in low for k in ("cool", "selenium", "cold", "industrial")):
            look.monochrome.toning_strength = 0.28
            look.monochrome.shadow_tone_ab = (0.001, -0.007)
            look.monochrome.highlight_tone_ab = (0.000, -0.002)
            mood_notes.append("cool selenium-toned shadows")

    # --- Era / Aesthetic Archetypes ---
    if any(k in low for k in ("1970", "70s", "seventies", "faded", "retro", "vintage", "nostalgic")):
        look.tone.black_lift = max(look.tone.black_lift, 0.032 if "faded" in low or "70" in low else 0.020)
        look.tone.white_ceiling = min(look.tone.white_ceiling, 0.962 if "faded" in low or "70" in low else 0.980)
        look.tone.highlight_rolloff = max(look.tone.highlight_rolloff, 0.65)
        look.tone.shadow_toe = max(look.tone.shadow_toe, 0.18)
        look.selective.global_saturation *= 0.88 if "faded" in low else 0.94
        look.split_tone.highlight_ab = (
            look.split_tone.highlight_ab[0] + 0.003,
            look.split_tone.highlight_ab[1] + 0.011,
        )
        look.split_tone.shadow_ab = (
            look.split_tone.shadow_ab[0] - 0.003,
            look.split_tone.shadow_ab[1] + 0.004 if "70" in low else look.split_tone.shadow_ab[1] - 0.004,
        )
        look.spatial.grain_intensity = max(look.spatial.grain_intensity, 0.22)
        look.spatial.grain_size = max(look.spatial.grain_size, 1.18)
        mood_notes.append("soft-faded analog print latitude")

    if any(k in low for k in ("summer", "golden", "sunlit", "sunny", "sunset")):
        look.wb_gains = (look.wb_gains[0] * 1.05, look.wb_gains[1] * 1.01, look.wb_gains[2] * 0.94)
        look.selective.hue_shift_deg["yellow"] = look.selective.hue_shift_deg.get("yellow", 0.0) - 8.0
        look.selective.hue_saturation["yellow"] = look.selective.hue_saturation.get("yellow", 1.0) * 1.08
        look.split_tone.highlight_ab = (
            look.split_tone.highlight_ab[0] + 0.003,
            look.split_tone.highlight_ab[1] + 0.012,
        )
        look.recommended_wb_kelvin = 5800
        mood_notes.append("sun-drenched golden-hour warmth")

    if any(k in low for k in ("tungsten", "night", "nocturnal", "neon", "streetlights", "cinematic")):
        if any(k in low for k in ("tungsten", "night", "nocturnal", "neon")):
            look.wb_gains = (look.wb_gains[0] * 0.90, look.wb_gains[1] * 0.99, look.wb_gains[2] * 1.13)
            look.split_tone.shadow_ab = (
                look.split_tone.shadow_ab[0] - 0.010,
                look.split_tone.shadow_ab[1] - 0.014,
            )
            look.split_tone.highlight_ab = (
                look.split_tone.highlight_ab[0] + 0.005,
                look.split_tone.highlight_ab[1] + 0.009,
            )
            look.selective.hue_shift_deg["green"] = look.selective.hue_shift_deg.get("green", 0.0) + 14.0
            look.spatial.halation_intensity = max(look.spatial.halation_intensity, 0.34)
            look.spatial.halation_radius = max(look.spatial.halation_radius, 4.6)
            look.spatial.bloom = max(look.spatial.bloom, 0.10)
            look.recommended_wb_kelvin = 3500
            mood_notes.append("tungsten-balanced night atmosphere with cool cyan shadows")
        else:
            # Generic cinematic: teal-shadow / warm-highlight separation + smooth highlight rolloff
            look.tone.highlight_rolloff = max(look.tone.highlight_rolloff, 0.68)
            look.tone.black_lift = max(look.tone.black_lift, 0.016)
            look.split_tone.shadow_ab = (
                look.split_tone.shadow_ab[0] - 0.007,
                look.split_tone.shadow_ab[1] - 0.010,
            )
            look.split_tone.highlight_ab = (
                look.split_tone.highlight_ab[0] + 0.004,
                look.split_tone.highlight_ab[1] + 0.008,
            )
            mood_notes.append("cinematic shadow-highlight color separation")

    if any(k in low for k in ("industrial", "bleach", "brutalist", "concrete", "gritty", "steel")):
        look.tone.contrast = max(look.tone.contrast, 1.16)
        look.selective.global_saturation *= 0.68
        look.split_tone.shadow_ab = (
            look.split_tone.shadow_ab[0] - 0.004,
            look.split_tone.shadow_ab[1] - 0.010,
        )
        look.split_tone.highlight_ab = (
            look.split_tone.highlight_ab[0] - 0.002,
            look.split_tone.highlight_ab[1] - 0.004,
        )
        look.spatial.grain_intensity = max(look.spatial.grain_intensity, 0.20)
        mood_notes.append("steely, restrained industrial palette")

    # --- Temperature & Tint ---
    if re.search(r"\bwarm\b", low) and "warm highlights" not in low:
        look.wb_gains = (look.wb_gains[0] * 1.045, look.wb_gains[1], look.wb_gains[2] * 0.955)
        look.split_tone.midtone_ab = (
            look.split_tone.midtone_ab[0] + 0.002,
            look.split_tone.midtone_ab[1] + 0.007,
        )
        mood_notes.append("inviting warm balance")
    if "warm highlights" in low:
        look.split_tone.highlight_ab = (
            look.split_tone.highlight_ab[0] + 0.004,
            look.split_tone.highlight_ab[1] + 0.014,
        )
        mood_notes.append("warm, sunlit highlights")
    if any(k in low for k in ("cold", "cool", "icy", "winter", "frosty")) and "cool shadows" not in low and "cooler shadows" not in low:
        look.wb_gains = (look.wb_gains[0] * 0.94, look.wb_gains[1] * 0.995, look.wb_gains[2] * 1.07)
        look.split_tone.shadow_ab = (
            look.split_tone.shadow_ab[0] - 0.005,
            look.split_tone.shadow_ab[1] - 0.011,
        )
        look.recommended_wb_kelvin = 4600
        mood_notes.append("cool atmospheric cast")
    if any(k in low for k in ("cool shadows", "cooler shadows", "cold shadows", "blue shadows", "teal shadows")):
        look.split_tone.shadow_ab = (
            look.split_tone.shadow_ab[0] - 0.007,
            look.split_tone.shadow_ab[1] - 0.014,
        )
        mood_notes.append("cool-toned shadow separation")

    # --- Contrast & Shadows / Highlights ---
    if any(k in low for k in ("high-contrast", "high contrast", "punchy", "dramatic", "crisp")):
        look.tone.contrast = max(look.tone.contrast, 1.24)
        look.tone.shadow_toe = min(look.tone.shadow_toe, -0.06)
        mood_notes.append("bold, sculptural contrast")
    elif any(k in low for k in ("low-contrast", "low contrast", "gentle", "subtle", "pastel", "airy")):
        look.tone.contrast = min(look.tone.contrast, 0.90)
        look.tone.shadow_toe = max(look.tone.shadow_toe, 0.16)
        mood_notes.append("delicate, open tonal contrast")

    if any(k in low for k in ("soft shadows", "lifted shadows", "open shadows", "matte")):
        look.tone.black_lift = max(look.tone.black_lift, 0.026)
        look.tone.shadow_toe = max(look.tone.shadow_toe, 0.22)
        mood_notes.append("soft, lifted shadow toe")

    if any(k in low for k in ("soft highlights", "creamy highlights", "filmic highlights")):
        look.tone.highlight_rolloff = max(look.tone.highlight_rolloff, 0.75)

    # --- Saturation & Selective Colors ---
    if any(k in low for k in ("desaturated", "muted", "understated", "subdued")) and "muted greens" not in low:
        look.selective.global_saturation *= 0.72 if "desaturated" in low else 0.85
        mood_notes.append("restrained, quiet saturation")
    elif any(k in low for k in ("vivid", "vibrant", "saturated", "rich color", "colorful")):
        look.selective.global_saturation *= 1.18
        look.selective.vibrance += 0.08
        mood_notes.append("lush, rich color density")

    if any(k in low for k in ("muted green", "subdued green", "olive green", "earthy green")):
        look.selective.hue_saturation["green"] = look.selective.hue_saturation.get("green", 1.0) * 0.68
        look.selective.hue_shift_deg["green"] = look.selective.hue_shift_deg.get("green", 0.0) - 8.0
        look.selective.hue_lightness["green"] = look.selective.hue_lightness.get("green", 0.0) - 0.012
        mood_notes.append("subdued, earthy foliage greens")

    if any(k in low for k in ("rich red", "deep red", "crimson")):
        look.selective.hue_saturation["red"] = look.selective.hue_saturation.get("red", 1.0) * 1.16
    if any(k in low for k in ("muted blue", "desaturated blue", "slate blue")):
        look.selective.hue_saturation["blue"] = look.selective.hue_saturation.get("blue", 1.0) * 0.75

    if mood_notes:
        look.mood = "Crafted darkroom palette featuring " + ", ".join(mood_notes) + "."
    return look


# ---------------------------------------------------------------------------
# Conversational Iterative Refinement ("a little warmer", "less digital", ...)
# ---------------------------------------------------------------------------

def _magnitude_scale(low: str) -> float:
    if any(w in low for w in ("tiny", "slightly", "subtle", "touch", "hint", "barely")):
        return 0.55
    if any(w in low for w in ("a little", "little", "bit", "gently", "softly")):
        return 0.75
    if any(w in low for w in ("much", "significantly", "strong", "heavily", "lot", "dramatically")):
        return 1.65
    return 1.0


def refine_look_nl(look: LookSpec, instruction: str) -> Tuple[LookSpec, List[str]]:
    """Apply a natural-language colorist refinement to a LookSpec, preserving immutability.

    Returns (updated_look, list_of_human_readable_changes).
    """
    updated = look.clone()
    updated.parent_version = look.version
    updated.version = look.version + 1
    low = instruction.strip().lower()
    scale = _magnitude_scale(low)
    changes: List[str] = []

    # Check scope restrictions ("without affecting highlights", "only shadows", "keep everything except shadows")
    shadows_only = any(
        p in low
        for p in (
            "shadow",
            "shadows",
            "darks",
            "blacks",
            "except the shadows",
            "only the shadows",
        )
    ) and (
        "without affecting" in low
        or "keep everything except" in low
        or "shadows cooler" in low
        or "shadows warmer" in low
        or "cooler shadows" in low
        or "warmer shadows" in low
        or "lift" in low
        or "deepen" in low
        or "crush" in low
    )
    highlights_only = any(
        p in low for p in ("highlight", "highlights", "brights", "whites")
    ) and not ("without affecting the highlights" in low or "without affecting highlights" in low)

    # 1. Shadow-only warmth/coolness ("make the shadows cooler without affecting the highlights")
    if shadows_only and any(w in low for w in ("cooler", "cool", "colder", "bluer", "cyan", "teal")):
        da = -0.006 * scale if any(w in low for w in ("cyan", "teal", "green")) else -0.0025 * scale
        db = -0.015 * scale
        sa, sb = updated.split_tone.shadow_ab
        updated.split_tone.shadow_ab = (sa + da, sb + db)
        changes.append(f"Shifted shadow split-tone cooler (OKLab dA={da:+.4f}, dB={db:+.4f}) while leaving highlights untouched.")
    elif shadows_only and any(w in low for w in ("warmer", "warm", "amber", "golden", "brown")):
        da = 0.0035 * scale
        db = 0.014 * scale
        sa, sb = updated.split_tone.shadow_ab
        updated.split_tone.shadow_ab = (sa + da, sb + db)
        changes.append(f"Warmed shadow split-tone (OKLab dA={da:+.4f}, dB={db:+.4f}) while leaving highlights untouched.")

    # 2. Highlight-only warmth/coolness/rolloff
    if highlights_only and any(w in low for w in ("warmer", "warm", "creamier", "golden")):
        ha, hb = updated.split_tone.highlight_ab
        updated.split_tone.highlight_ab = (ha + 0.003 * scale, hb + 0.010 * scale)
        changes.append("Warmed highlight roll-off toward creamy ivory.")
    elif highlights_only and any(w in low for w in ("cooler", "cool", "crisper", "cleaner")):
        ha, hb = updated.split_tone.highlight_ab
        updated.split_tone.highlight_ab = (ha - 0.002 * scale, hb - 0.009 * scale)
        changes.append("Cooled highlight tint for cleaner whites.")
    if highlights_only and any(w in low for w in ("softer", "soft", "rolloff", "roll-off", "compress", "protect", "less harsh")):
        updated.tone.highlight_rolloff = float(min(0.95, updated.tone.highlight_rolloff + 0.14 * scale))
        changes.append(f"Increased filmic highlight shoulder roll-off to {updated.tone.highlight_rolloff:.2f}.")

    # 3. Shadow lift / depth ("keep everything except the shadows" + lift/soften/deepen)
    if any(w in low for w in ("shadow", "black", "matte", "fade")):
        if any(w in low for w in ("lift", "softer", "open", "lighter", "matte", "more faded", "fade")):
            updated.tone.black_lift = float(min(0.10, updated.tone.black_lift + 0.012 * scale))
            updated.tone.shadow_toe = float(min(0.50, updated.tone.shadow_toe + 0.09 * scale))
            changes.append(
                f"Opened shadows (black_lift={updated.tone.black_lift:.3f}, shadow_toe={updated.tone.shadow_toe:.2f})."
            )
        elif any(w in low for w in ("deeper", "deepen", "darker", "crush", "richer", "less faded", "tighter")):
            updated.tone.black_lift = float(max(0.0, updated.tone.black_lift - 0.012 * scale))
            updated.tone.shadow_toe = float(max(-0.30, updated.tone.shadow_toe - 0.10 * scale))
            changes.append(
                f"Deepened shadows (black_lift={updated.tone.black_lift:.3f}, shadow_toe={updated.tone.shadow_toe:.2f})."
            )

    # 4. Global temperature ("a little warmer" / "cooler") when NOT restricted to shadows/highlights
    if not shadows_only and not highlights_only:
        if any(w in low for w in ("warmer", "warm up", "more warm", "golden")):
            r, g, b = updated.wb_gains
            updated.wb_gains = (r * (1.0 + 0.032 * scale), g, b * (1.0 - 0.032 * scale))
            ma, mb = updated.split_tone.midtone_ab
            updated.split_tone.midtone_ab = (ma + 0.0015 * scale, mb + 0.005 * scale)
            changes.append("Warmed overall white balance and midtone warmth.")
        elif any(w in low for w in ("cooler", "cool down", "colder", "bluer")):
            r, g, b = updated.wb_gains
            updated.wb_gains = (r * (1.0 - 0.032 * scale), g, b * (1.0 + 0.035 * scale))
            ma, mb = updated.split_tone.midtone_ab
            updated.split_tone.midtone_ab = (ma - 0.0015 * scale, mb - 0.005 * scale)
            changes.append("Cooled overall white balance and midtone tone.")

    # 5. "Less digital-looking" / "more analog" / "more filmic"
    if any(p in low for p in ("less digital", "more analog", "more filmic", "organic", "film-like")):
        updated.tone.highlight_rolloff = float(min(0.92, updated.tone.highlight_rolloff + 0.16 * scale))
        updated.tone.black_lift = float(min(0.05, max(updated.tone.black_lift, 0.010) + 0.006 * scale))
        updated.tone.white_ceiling = float(max(0.955, updated.tone.white_ceiling - 0.008 * scale))
        updated.selective.highlight_saturation = float(max(0.70, updated.selective.highlight_saturation - 0.08 * scale))
        updated.selective.shadow_saturation = float(max(0.75, updated.selective.shadow_saturation - 0.06 * scale))
        updated.spatial.grain_intensity = float(min(0.45, max(updated.spatial.grain_intensity, 0.12) + 0.05 * scale))
        updated.spatial.halation_intensity = float(min(0.55, updated.spatial.halation_intensity + 0.04 * scale))
        changes.append(
            "Softened highlight shoulder, rolled off highlight/shadow chroma, gently lifted black floor, "
            "and nudged accompanying .film grain/halation recipe for a more organic analog feel."
        )

    # 6. Selective hues ("more subdued greens", "warmer skin", "richer blues", etc.)
    for hue_name, keywords in (
        ("green", ("green", "greens", "foliage", "leaves")),
        ("blue", ("blue", "blues", "sky", "skies")),
        ("red", ("red", "reds")),
        ("orange", ("orange", "oranges", "skin", "skin tone", "skin tones")),
        ("yellow", ("yellow", "yellows")),
        ("cyan", ("cyan", "cyans", "aqua", "teal")),
        ("magenta", ("magenta", "magentas", "purple", "purples")),
    ):
        if any(k in low for k in keywords):
            if any(w in low for w in ("subdued", "muted", "less", "desaturate", "tame", "calm", "quieter", "soft")):
                cur = updated.selective.hue_saturation.get(hue_name, 1.0)
                updated.selective.hue_saturation[hue_name] = float(max(0.35, cur * (1.0 - 0.18 * scale)))
                if hue_name == "green":
                    updated.selective.hue_shift_deg["green"] = updated.selective.hue_shift_deg.get("green", 0.0) - 4.0 * scale
                changes.append(f"Subdued {hue_name} saturation to {updated.selective.hue_saturation[hue_name]:.2f}x.")
            elif any(w in low for w in ("more", "richer", "vivid", "vibrant", "pop", "punch", "boost", "deeper")):
                cur = updated.selective.hue_saturation.get(hue_name, 1.0)
                updated.selective.hue_saturation[hue_name] = float(min(1.55, cur * (1.0 + 0.16 * scale)))
                changes.append(f"Boosted {hue_name} saturation to {updated.selective.hue_saturation[hue_name]:.2f}x.")

    # 7. Contrast & global saturation / exposure
    if any(w in low for w in ("more contrast", "punchier", "higher contrast", "crisper", "snappier")):
        updated.tone.contrast = float(min(1.55, updated.tone.contrast + 0.10 * scale))
        changes.append(f"Increased midtone contrast to {updated.tone.contrast:.2f}.")
    elif any(w in low for w in ("less contrast", "softer contrast", "flatter", "gentler")):
        updated.tone.contrast = float(max(0.70, updated.tone.contrast - 0.10 * scale))
        changes.append(f"Reduced midtone contrast to {updated.tone.contrast:.2f}.")

    if any(w in low for w in ("more saturated", "more vibrant", "more color", "richer color")):
        updated.selective.global_saturation = float(min(1.50, updated.selective.global_saturation * (1.0 + 0.10 * scale)))
        changes.append(f"Increased global saturation to {updated.selective.global_saturation:.2f}.")
    elif any(w in low for w in ("less saturated", "more muted", "desaturate", "less color")) and not any(
        k in low for k in ("green", "blue", "red", "yellow", "orange", "cyan", "magenta")
    ):
        updated.selective.global_saturation = float(max(0.30, updated.selective.global_saturation * (1.0 - 0.12 * scale)))
        changes.append(f"Reduced global saturation to {updated.selective.global_saturation:.2f}.")

    if any(w in low for w in ("brighter", "lighter", "overexpose", "pull up")):
        updated.tone.exposure_ev = float(min(1.5, updated.tone.exposure_ev + 0.20 * scale))
        changes.append(f"Raised exposure bias to {updated.tone.exposure_ev:+.2f} EV.")
    elif any(w in low for w in ("darker", "moodier", "underexpose", "pull down")):
        updated.tone.exposure_ev = float(max(-1.5, updated.tone.exposure_ev - 0.20 * scale))
        changes.append(f"Lowered exposure bias to {updated.tone.exposure_ev:+.2f} EV.")

    if not changes:
        changes.append(
            f"Recorded qualitative note '{instruction}' (no automatic parameter delta matched; apply explicit parameter flags to adjust)."
        )

    updated.change_summary = f"v{updated.version} (from v{look.version}): {instruction} — " + " ".join(changes)
    return updated, changes
