# payload/q7: route-B staged photography engine (Q7)

Status: `[SRC]` `[RE]` `[EMU]` `[HOST]`. Offline only, **not run on a camera**. RAM-only by
design: no flash, bootflag, NVRAM or MPU writes. The only card writes are Silver Lantern's own
`A:/SL/Snnnn_kk.JPG` outputs.

## The pair

Q7 is two files on an ordinary FAT16 card:

| File | Size | Lives in | Role |
|---|---|---|---|
| `AUTOEXEC.BIN` (`runtime/sl_r78_30d.c` via `payload/r78/build.sh`) | load + BSS ≤ 8 KiB | `[0x17E000, 0x180000)` | Coexistence, CtrlSrv, window, LCD power, card session (R-29), SHA-256 pairing, loading and freeing the module |
| `A:/SL/ENGINE.BIN` (`main.c`, `ui.c`, `develop.c`, `bracket.c` + frozen engine) | about 48 KB | Canon app heap `0xFFB17F1C`, only while the menu is open | Menu logic, 4bpp rows, DCF discovery, CR2 → JPEG |

- **Loading:** the resident loads `ENGINE.BIN` when the menu opens (`MENU` → Trash, or `JUMP` in
  IDLE) and frees it when the menu closes. Shooting therefore holds 0 B of Canon's heap.
- **Pairing:** the resident accepts only the `ENGINE.BIN` whose SHA-256 it was built with
  (`pair.inc`), so the pair is always built together.
- **Interface:** `q7.h` is the ABI. The module's only entry point is
  `q7_entry(op, arg)` at offset 0.

Menu: `FILM` (14 stocks, grain, highlights, contrast, `KEEP CR2` locked on), `EXP` (3-frame HDR
1 EV / 2 EV, 2X–4X multi-exposure, NR, ADD/AVG/LIGHTEN/DARKEN blend), `SYS` (live heap and state),
`DEV` (`> DEVELOP LATEST`, state, code, row, output name, frames).

`DEVELOP LATEST` works on the newest DCF folder in `A:/DCIM` (`100`–`999`). It takes the 1–4 newest
`XXXXnnnn.CR2` there and writes `A:/SL/Snnnn_kk.JPG` (exclusive name, `kk` = 00–99, `nnnn` from the
newest CR2). Originals are only ever opened read-only.

## Card session (R-29, `RESEARCH.md` §4ac)

- **Lock:** `card_lock` calls Canon's `CfProtectOn` only after proving that `SRec_Cf` is parked in
  its receive queue or at its `RecordCfEventFlag` gate. It re-proves this under IRQ lock and
  records Canon's protect generation `[0x1BEC]`.
- **Per-call check:** the module calls `check()` before every card call and every developed row.
  - `CANCEL` (MENU/JUMP/DELETE/PLAY, half-shutter, capture) closes the files and removes the
    partial output.
  - `LOST` (generation moved, recorder unparked, power-off) stops with no further card call.
- **Unlock:** `card_unlock` calls `CfProtectOff` only while the generation is unchanged.
- **Yield:** the job sleeps one tick every 8 rows so `PowerMgr` (32) keeps running.

## Build and verify (WSL)

```sh
OUT=$HOME/sl-q7 bash payload/q7/build.sh          # SL/ENGINE.BIN, pair.inc, AUTOEXEC.BIN
python3 tools/q7_photo_check.py $HOME/sl-q7 IMG_A.CR2 IMG_B.CR2   # two EOS 30D CR2s (private)
python3 tools/q7_rom_check.py  /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/r78_check.py     /path/to/item1_MAIN_FIRMWARE.bin
python3 tools/loader_contract_check.py /path/to/30D_F87F0000_64K.bin \
    --main /path/to/item1_MAIN_FIRMWARE.bin \
    --payload $HOME/sl-q7/boot/r78.bin --symbols $HOME/sl-q7/boot/r78.syms
python3 tools/autoload_card.py self-test --payload $HOME/sl-q7/AUTOEXEC.BIN
python3 tools/q7_card.py self-test $HOME/sl-q7
python3 tools/q7_card.py build $HOME/sl-q7 Q7.img && python3 tools/q7_card.py verify $HOME/sl-q7 Q7.img
```

| Check | What it runs |
|---|---|
| `q7_photo_check.py` | The exact `ENGINE.BIN` under qemu-arm (ARM926) over real EOS 30D CR2s with POSIX services. Covers every film, HDR, multi-exposure, NR and blend mode, the stack watermark and arena high-water marks, cancel and loss unwinds, and original-CR2 hashes. |
| `q7_rom_check.py` | Canon's real kernel objects and `SRec_Cf` body in Unicorn against the built resident's `card_lock`/`card_unlock`. Six scenarios, each with a resident mutant that must fail. |
| `r78_check.py` | The whole resident with the whole module in Canon's GUI, CtrlSrv and heap code, including `develop_session`: `DEV` → `SET` through Canon's FIO and dirLib wrappers with half-shutter, MENU and card-loss interruptions. |

Host and emulator success is not evidence of camera compatibility (`AGENTS.md`). The CR2
fixtures are private photographs and never enter Git.
