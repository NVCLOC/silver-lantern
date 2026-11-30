#!/bin/bash
cd "$(dirname "$0")/.."
make sl >/dev/null 2>&1 || exit 1
OUT=../docs/samples
for p in portra400 velvia50 trix400 cinestill800t ektar100 superia400; do
  ./sl film profiles/$p.film $OUT/scene.ppm $OUT/out_$p.ppm >/dev/null && echo "  film $p"
done
./sl film profiles/tmax3200.film $OUT/scene.ppm $OUT/out_tmax3200_dn.ppm --denoise >/dev/null && echo "  film tmax3200 +denoise"
# double exposure: scene over scene2 in several modes
for m in add avg lighten screen_na; do :; done
for m in add avg lighten; do
  ./sl expo $m $OUT/dx_$m.ppm $OUT/scene2.ppm $OUT/scene.ppm >/dev/null && echo "  expo $m"
done
# 9-exposure additive stack (same two alternating) to prove N>2
./sl expo add $OUT/dx_stack9.ppm $OUT/scene2.ppm $OUT/scene.ppm $OUT/scene2.ppm $OUT/scene.ppm $OUT/scene2.ppm $OUT/scene.ppm $OUT/scene2.ppm $OUT/scene.ppm $OUT/scene2.ppm >/dev/null && echo "  expo add x9"
echo "samples done"
