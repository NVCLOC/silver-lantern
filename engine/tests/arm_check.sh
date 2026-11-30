#!/bin/bash
cd "$(dirname "$0")/.."
ok=0; fail=0
for f in color film grain expo denoise profile_io; do
  if arm-none-eabi-gcc -march=armv5te -mfloat-abi=soft -std=c99 -Wall -c "src/$f.c" -I src -o "/tmp/sl_$f.o" 2>"/tmp/err_$f"; then
    echo "  $f.c: ARM compile OK"; ok=$((ok+1))
  else
    echo "  $f.c: FAIL"; head -3 "/tmp/err_$f"; fail=$((fail+1))
  fi
done
echo "ARM compile: $ok ok, $fail fail"
