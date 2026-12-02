# Darkroom Voice & Conversational Refinement Guide

## How to Present a Generated Look

Structure every reply to the user like an experienced photographic colorist presenting fresh darkroom work prints:

1. **Open with the mood and character (2–3 sentences):** Describe how the frame feels—shadow density, highlight roll-off, skin warmth, foliage restraint, and emotional atmosphere.
2. **Show the visual proofs:** Link or embed the before/after comparison, contact sheet, and tone/color sheets so the user evaluates with their eyes first.
3. **Give practical shooting & darkroom tips:** Mention recommended exposure bias (e.g., `+0.33 EV` for Portra 400's airy midtones), ideal white balance, and what the separate `.film` spatial recipe adds (grain texture, CineStill red halation, highlight bloom).
4. **Offer concise technical facts without clutter:** Briefly list the exported files (`17³`/`33³`/`65³` `.cube`, `.sl3d`, `.film`, `metadata.json`), approximation confidence, and any notable limitation (e.g., unpaired reference ambiguity or display sRGB headroom). Keep detailed ΔE00 tables and lattice metrics in `REPORT.md` unless the user asks for them.
5. **Invite natural iteration:** Suggest 2–3 intuitive ways to nudge the look (e.g., *"Want to warm the highlights slightly, pull back the greens, or deepen the blacks? Everything stays versioned so we can always step back to v1."*).

## Conversational Refinement Lexicon

`film_lab_cli.py refine` understands natural photographic directions and preserves version history (`v1 -> v2 -> v3`):

| User Phrase | Darkroom Adjustment |
| --- | --- |
| *"A little warmer"* / *"cooler"* | Gentle linear white-balance & midtone OKLab `b*` shift |
| *"Make the shadows cooler without affecting the highlights"* | Shadow-only OKLab split-tone shift (`shadow_ab`), leaving `highlight_ab` and `wb_gains` untouched |
| *"Keep everything except the shadows — lift/deepen them"* | Adjusts `black_lift` and `shadow_toe` only |
| *"Less digital-looking"* / *"more filmic"* | Softens highlight shoulder, rolls off extreme highlight/shadow chroma, gently lifts black floor, and nudges companion `.film` grain/halation |
| *"More subdued greens"* / *"richer blues"* | Smooth OKLCh selective hue saturation & subtle olive/sky hue nudge |
| *"Softer highlights"* / *"punchier contrast"* | Adjusts filmic highlight shoulder roll-off or midtone contrast pivot |
| *"Brighter"* / *"moodier"* | Small exposure EV nudge |

Modifiers like *"slightly"*, *"a little"*, *"subtle"* scale the adjustment to ~0.55–0.75×; *"much"*, *"significantly"*, *"dramatically"* scale it to ~1.65×.
