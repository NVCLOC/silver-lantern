# Silver Lantern Film Lab — Invocation Examples

## Conversational Prompts That Activate This Skill

- *"Make me a Portra 400 LUT for my Canon photos."*
- *"Make my Canon photographs look like this reference."*
- *"Create a film simulation based on these five photographs."*
- *"Reproduce the grading in this before-and-after pair."*
- *"Create a warm vintage look with muted greens."*
- *"Make this LUT suitable for Silver Lantern."*
- *"Make the shadows cooler without affecting the highlights."*
- *"Take v1 and make it feel less digital-looking, with softer highlights."*

## End-to-End CLI Examples

### 1. Named Film Stock Emulation
```bash
python scripts/film_lab_cli.py stock "Kodak Portra 400" \
  -o ./work/portra \
  --photo ./photos/daylight_portrait.jpg \
  --photo ./photos/overcast_street.jpg
```

### 2. Natural-Language Creative Brief
```bash
python scripts/film_lab_cli.py describe \
  "Muted greens, warm highlights and soft shadows" \
  --name "Summer Sage" \
  -o ./work/looks \
  --photo ./photos/garden.jpg
```

### 3. Paired Before-and-After Optimization
```bash
python scripts/film_lab_cli.py match \
  --before ./pairs/IMG_001_neutral.jpg \
  --after ./pairs/IMG_001_graded.jpg \
  --name "Matched Editorial" \
  --slug matched-editorial \
  -o ./work/matches
```

### 4. Unpaired Reference Photograph(s) Matching
```bash
python scripts/film_lab_cli.py match \
  --reference ./refs/ref_01.jpg \
  --reference ./refs/ref_02.jpg \
  --reference ./refs/ref_03.jpg \
  --photo ./my_canon/IMG_8676.jpg \
  --name "Autumn Editorial" \
  --slug autumn-editorial \
  -o ./work/matches
```

### 5. Iterative Non-Destructive Refinement (`v1` -> `v2`)
```bash
python scripts/film_lab_cli.py refine \
  ./work/portra/portra-400 \
  "make the shadows cooler without affecting the highlights" \
  --photo ./photos/daylight_portrait.jpg
```

### 6. Convert `.cube` to Silver Lantern `.sl3d` & Inspect
```bash
python scripts/film_lab_cli.py inspect ./work/portra/portra-400/v1/portra-400_33.cube
python scripts/film_lab_cli.py convert \
  ./work/portra/portra-400/v1/portra-400_17.cube \
  ./work/portra/portra-400/v1/portra-400_17.sl3d
```
