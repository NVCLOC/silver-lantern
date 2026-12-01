# Silver Lantern Icon - Branding Assets

Original icon variations combining a vintage silver lantern with a photographic aperture motif. Designed for Silver Lantern's professional photographic firmware identity with a retro digital-camera aesthetic.

**Selected official icon:** V3 Shutter Lantern Mark (refined for small-size legibility; original editable source preserved).

## Palette

| Role | Hex | Notes |
|---|---|---|
| Charcoal (dark) | `#14171B` | Deep shadow / outline |
| Charcoal | `#1E2228` | Primary dark |
| Charcoal 2 | `#2A2F38` | Body fill |
| Silver dark | `#6E7680` | Metal shadow |
| Silver mid | `#9AA3AE` | Mid metal |
| Silver | `#C8CDD4` | Primary metal |
| Silver light | `#E6E9ED` | Highlight |
| Amber deep | `#C07A10` | Glow shadow |
| Amber | `#F0A020` | Primary warm glow |
| Amber light | `#FFBE45` | Glow highlight |

## V3 Shutter Lantern Mark (official, refined)

Compact, bold lantern silhouette with a large aperture/shutter lens and amber core. Refined dithering preserves the silhouette and amber aperture while improving 16–32px legibility.

| Asset | File | Notes |
|---|---|---|
| Original editable source | `sl-icon-v3-shutter-lantern.pcraft` | Preserved original V3 layered source |
| Refined editable source | `sl-icon-v3-shutter-lantern-refined.pcraft` | Preserved refined layered source |
| 256px PNG | `sl-icon-v3-shutter-lantern-256.png` | Transparent, subtle dither (Bayer4, cell 1, strength 20) |
| 128px PNG | `sl-icon-v3-shutter-lantern-128.png` | Transparent, subtle dither |
| 64px PNG | `sl-icon-v3-shutter-lantern-64.png` | Transparent, subtle dither |
| 48px PNG | `sl-icon-v3-shutter-lantern-48.png` | Transparent, subtle dither |
| 32px PNG | `sl-icon-v3-shutter-lantern-32.png` | Transparent, very light dither (strength 10) |
| 24px PNG | `sl-icon-v3-shutter-lantern-24.png` | Transparent, very light dither |
| 16px PNG | `sl-icon-v3-shutter-lantern-16.png` | Transparent, very light dither |
| 128px indexed 16-color | `sl-icon-v3-shutter-lantern-128-indexed16.png` | Paletted PNG (P mode, 16 colors) for embedded GUI use |
| 64px indexed 16-color | `sl-icon-v3-shutter-lantern-64-indexed16.png` | Paletted PNG (P mode, 16 colors) for embedded GUI use |

## Other variations (exploration)

| Variation | Description | Editable source | 128px | 48px | 24px |
|---|---|---|---|---:|---:|
| V1 Lantern Aperture | Front-facing vintage lantern with a 6-blade aperture iris in the glass chamber and amber core glow. | `sl-icon-v1-lantern-aperture.pcraft` | `sl-icon-v1-lantern-aperture-128.png` | `sl-icon-v1-lantern-aperture-48.png` | `sl-icon-v1-lantern-aperture-24.png` |
| V2 Aperture Beacon | Camera aperture blades form the outer silhouette; a small vintage lantern with amber flame sits in the center opening. | `sl-icon-v2-aperture-beacon.pcraft` | `sl-icon-v2-aperture-beacon-128.png` | `sl-icon-v2-aperture-beacon-48.png` | `sl-icon-v2-aperture-beacon-24.png` |

## Production notes

- Created in DitherShop (local MCP/bridge session) as 128x128 shape-layer compositions using actual DitherShop commands (`shape.create`, `layer.mergeVisible`, `filter.gallery.paletteDither`, `image.imageSize`, `doc_save`).
- V3 refinement: reduced dither strength for legibility (20 for 256–48px, 10 for 32–16px), Bayer 4x4, cell size 1, project palette. Silhouette and amber aperture preserved.
- 16-color indexed variants generated as paletted PNGs (P mode, 16 colors) from refined V3 exports for embedded GUI use.
- Editable `.pcraft` sources preserved; original V3 pcraft retained alongside refined pcraft.
- DitherShop Active working copies: `D:\CannonEDITED\Dithershop\Active\silver-lantern-branding\`.
- No generative image models or borrowed logos were used.