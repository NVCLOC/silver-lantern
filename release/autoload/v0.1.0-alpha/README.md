# Autoload artifact v0.1.0-alpha -- WITHHELD

This record classifies the route-B normal-boot artifact built by this branch. It is **not a
release** and must not be copied to a camera or card.

- Artifact form: `autoload-binary` (`sl_autoload.bin` + a bootable FAT16 `card.img`).
- Entry: `bootflag-autoload`; the artifact itself starts at normal power-on only if the 30D
  bootflag is set and the bootloader loads `AUTOEXEC.BIN`.
- Verdict: **`deployable: false`** (`GATE.json`). The loading gate withholds it because the
  route's required prerequisites are not `[EXEC]` on the 30D: bootloader marker semantics,
  card markers, the MPU acknowledgement, the card-removal fallback, `DisableBootDisk`'s
  observed effect, the per-body backup, and resident-while-shooting. See
  `release/fir/v0.1.0-alpha/LOADING_EVIDENCE.json` and `docs/AUTOLOAD_PATH.md` §6.
- What is verified: `[SRC]` `[HOST]` `[EMU]` only. `payload/autoload/check.sh` builds the
  image, executes it and Canon's real 1.0.6 startup path at six load bases, rejects the
  controls, verifies the card, and keeps the gate closed. No camera, card, flash, NVRAM or MPU
  was touched.

`GATE.json` is generated deterministically by:

```
ROM=/path/to/item1_MAIN_FIRMWARE.bin bash payload/autoload/check.sh
# or:
python3 tools/autoload_check.py --rom ... --payload ... --symbols ... \
    --gate-json release/autoload/v0.1.0-alpha/GATE.json
```

The measurements in it hash the built payload and card; the binary artifacts are not
committed (they are build outputs). The gate is structural: a synthetic route with every
required prerequisite `[EXEC]` passes, so it is not hardcoded false.
