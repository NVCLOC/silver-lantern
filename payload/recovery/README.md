# payload/recovery -- offline qualification and recovery AUTOEXEC.BIN images

Status: `[SRC]` `[RE]` `[EMU]` `[HOST]`. **Offline only. Not authorized for hardware execution. Not deployable.**

This directory holds the four offline-verifiable route-B (`AUTOEXEC.BIN`) qualification
and recovery images required by `docs/CF_BOOT_CONFIG_REASSESSMENT_30D.md` (§5.2, §5.3, §7)
and `docs/NATIVE_STARTUP_REVIEW_30D.md` (§8 Q3):

| Image | Gate | Flash writes | Purpose |
|---|---|---|---|
| `passthrough/` | Q3 (M1 before hardware) | **0** (read-only) | Replays mode 1's CF power-down (`0x101CA8`), checks 30D 1.0.6 ROM words, and jumps directly to `0xFF810000` with no SL runtime, reserve, clone, or task. |
| `repair_ramexec/` | **M4** (withheld) | 1 sector-0 erase + 8 halfword programs via resident `FLAG_WRITE(0)` (`0x103A50`) | Offline-verified repair for the R-62 RAM-exec tear (`[0xF8000008] != -1`). Programs flagged stock `{0, -1, -1, -1}`: the bootflag stays set, so a marked card can still boot even if the tear followed an interrupted update and the main firmware is torn. Refuses with 0 writes unless `[0xF8000008] != -1` and the stage-2 fingerprint matches. Verifies all 16 bytes (closing Canon's DF2 8-byte verify gap). Pristine stock follows with `clear_bootflag/` once a card-less power-on has reached Canon. |
| `clear_bootflag/` | **M4** (withheld) | **0 erases**, 2 halfword programs (`0xF8000004`/`0xF8000006` -> `0`) via resident unlock-bypass primitives (`0x101BAC`/`0x1017CC`/`0x1017BC`/`0x1017F4`/`0x101BD0`) | Erase-free bootflag clear (R-62 / R-76). Refuses with 0 writes unless marker clear, bootflag `-1`, RAM-exec `-1`, and stage-2 fingerprint matches. Every power-loss tear yields `FLAGGED_STOCK` or `STOCK` (0 `RAM_EXEC`, 0 `SECTOR0_TORN`). |
| `disarm_marker/` | **M4** (recovery only, Q2 §8.5) | **0 erases**, 2 halfword programs (`0xF8000000`/`0xF8000002` -> `0`) via the same resident primitives | Exit for the Q2 enabler's erased-sector tear (marker, bootflag and RAM-exec all `-1`), which `repair_ramexec` refuses. Programs the marker to `0`, giving flagged stock `{0, -1, -1, w3}`. Refuses with 0 writes on any other state and on a wrong stage-2 fingerprint. Every cut leaves the state unchanged or flagged stock (RP6). Not for an interrupted official update: there the armed marker is Canon's way back. |

All four images stay outside the FIR and autoload release pipelines. Both release gates
(`release/fir/v0.1.0-alpha/GATE.json` and `release/autoload/v0.1.0-alpha/GATE.json`) remain
`WITHHELD`. Verify offline with:

```sh
python3 -I tools/recovery_payloads_check.py \
    /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin
```
