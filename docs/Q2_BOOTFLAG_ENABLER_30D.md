# Q2: the bootflag enabler FIR for the EOS 30D (fw 1.0.6) — implementation, verification, M1/M4 review

Prepared 2026-12-02 on `platform/q2-bootflag-fir-c4e1` (worktree
`C:/Users/Ari/.t3/worktrees/silver-lantern/q2-bootflag-fir-c4e1`), from `a5430bf`. Offline only:
nothing was run on a camera, no card was written, and nothing was deployed. Both release gates
are unchanged (`WITHHELD`). Tags follow `PROJECT_STATE.md`.

## 1. Verdict

**Q2 is ready for the user's supervised physical run, conditional on Q1.**
- If Q1 shows no UI response with the D-FLAGS-0 card, the bootflag is already `-1`. Skip Q2
  entirely and go to Q3. The FIR would only show `ALREADY SET: NO WRITE`.
- If Q1 shows a stock boot, Q2 may run from the operator sheet (§8).
- The user has accepted enabling the CF bootflag as the one intentional persistent change. That
  acceptance is the M4 authorization for this single write. The sheet asks the operator to
  confirm it on the day, together with the two R-62-class windows it implies (§6.3).

Basis:
1. **The write is Canon's own.** The FIR adds no flash code. Its one persistent effect is
   Canon's block read-modify-write `0x8022A8(0xF8000004, -1)`. Canon's update runs the same
   routine twice per update on the same 8 KB sector, from the same message task (case 2,
   `0x806360`/`0x806390`). Canon's MTD is installed on the path the FIR takes, before the FIR
   check (EN2, `[RE]`).
2. **It writes only on purpose, once.** The first key only reads. The write needs SET on the
   action page and then SET again, and any dial step disarms. Sector 0 and Canon's MTD
   geometry are read again just before the write. After a write, nothing can write again
   (EN3, EN5).
3. **Every outcome is verified, and every failure has an exit.** The result is checked against
   rc, all four words and the rest of the sector (EN4, EN6). Every power-loss point of the write
   is classified by this body's bootloader model. Each class with a card exit is run end to end
   through that exit's recovery image (EN7). The one class without a card exit is the same one
   that R-62 already carries for every route-A launch (§6.3).
4. **It is reproducible and controlled.** The FIR, the blob and every card image rebuild
   byte-identically. 17/17 mutated builds are rejected (§5).

Not evidenced, carried as risks: the MPU's reaction to Canon's write routine running without
Canon's `{0x61,2}` / `{0x61,3}` bracket (new **R-80**), and the duration of the write. These are
host and emulator results only. Nothing here is evidence of camera behaviour.

## 2. What the FIR does

**Container.** The FIR is packaged exactly like the hardware-verified SL input FIR
(`tools/sl_input_fir.place`). It is Canon's 1.0.6 flasher, byte-exact apart from two words:
- the dialog draw callback `0x801C60` → `sl_draw`;
- the message-task case-7 word `0x806280` → `sl_msg7`.

A failing data index makes Canon's FIR check take its error path, so the flasher only opens its
dialog. The blob (`payload/text/bootflag.c` with the unchanged `sl_text.c` and `sl_input.c`)
sits at `0x904A00`. The file is `30D00107.FIR` (version string `1.0.7`).

**Sequence** (the blob runs in Canon's message task, between Canon's MPU key callback and
Canon's case-7 relay):

| Step | Trigger | What happens | Flash |
|---|---|---|---|
| 0 | dialog opens | `Q2 BOOTFLAG ENABLER 1` / `SET: READ SECTOR 0` / `NOTHING WRITTEN` | nothing read |
| 1 | first key event (any) | reads words 0–3, counts bytes `0xF8000010`–`0xF8001FFF` that are not `0xFF`, reads the board ID word `0xF8002014`, runs Canon's MTD lookup; decides (§3) | read only |
| 2 | QCD | pages `00` words, `01` rest and board ID, `02` action (wraps both ways) | — |
| 3 | SET on page `02` with `CLEAR` | `ARMED: SET WRITES` | — |
| 3a | any dial step while armed | back to `CLEAR`, page moves | — |
| 4 | SET while armed | reads sector 0 again and must match, MTD lookup again must give block `{0, 0x2000}` at `0xF8000000`; then `WRITING: DO NOT TOUCH`, then Canon's `0x8022A8(0xF8000004, 0xFFFFFFFF)` | Canon's erase of sector 0 + 4096 halfword programs |
| 5 | after the call | rc must be 0, word 1 `-1`, words 0/2/3 unchanged, rest still erased → `BOOTFLAG SET: VERIFIED`; otherwise `WRITE FAILED`; page `00` then shows the words read back | read only |

Screens (`NN` is the page): page `00` is `00 SECTOR 0 F8000000` / `W0 xxxxxxxx W1 xxxxxxxx` /
`W2 xxxxxxxx W3 xxxxxxxx`. Page `01` is `01 REST AND BOARD ID` / `REST USED xxxx` /
`ID xxxxxxxx`. Page `02` is `02 ENABLE BOOTFLAG` / state / `WHY xx RC xxxxxxxx`. States:
`CLEAR: SET TWICE WRITES`, `ARMED: SET WRITES`, `WRITING: DO NOT TOUCH`,
`ALREADY SET: NO WRITE`, `REFUSED: NO WRITE`, `BOOTFLAG SET: VERIFIED`, `WRITE FAILED`.

Input follows AGENTS.md: SET and the Quick Control Dial (`0xA6`, `0xAA`, both `[EXEC]` in the
SL input FIR). The Main Dial sent nothing in the flasher on hardware, and MENU is unassigned.

**Why no MPU message.** Canon's case 2 sends `{0x61,2}` before its first RMW (`0x806330`) and
`{0x61,3}` after the update (`0x806398`). The enabler sends neither. What `{0x61,3}` makes the
MPU do (restart, power-off) is untraced, and the MPU's acknowledgement of `{0x61,2}` is B-R2.
Without them, the MPU stays in the `{0x61,1}` session in which the SL text and input FIRs ran
for minutes on this body (`[EXEC]`). The cost is R-80: for the write's duration, Canon's routine
runs while the MPU has not been told that a write is in progress (§6.3).

## 3. Decision on the first key (EN3)

The launch has just rewritten sector 0. Canon's update mode programs back words 0–2 as read,
forces word 3 to `-1` and leaves the rest erased (DF1). A stock body therefore shows
`{0, 0, -1, -1}` and `REST USED 0000`.

| Sector 0 at the first key | Shown | WHY | Write possible |
|---|---|---|---|
| word 1 `= -1` (any other words) | `ALREADY SET: NO WRITE` | `00` | never |
| word 0 `= -1` | `REFUSED: NO WRITE` | `01` marker armed | never |
| word 2 `≠ -1` | `REFUSED` | `02` RAM-exec | never |
| word 3 `≠ -1`, or any rest byte `≠ 0xFF` | `REFUSED` | `03` not the launch's rewrite | never |
| Canon's MTD does not give block `{0, 0x2000}` at `0xF8000000` | `REFUSED` | `04` | never |
| otherwise (word 1 `≠ -1`: `0` or any other value) | `CLEAR: SET TWICE WRITES` | `00` | yes |
| sector 0 or the geometry changed between step 1 and step 4 | `REFUSED` | `05` | never (checked again just before the write) |

The order follows the bootloader's own reading of the words: a flag already `-1` needs no
write. A marker or RAM-exec word in the wrong state belongs to a tear that has its own exit
(§6), and the enabler never erases over one.

## 4. `[RE]` facts the FIR relies on (EN2, re-read on every run)

| Address | Fact |
|---|---|
| `0x800030`, `0x800090`–`0x800098`, `0x8000B8` | FIR entry: `r0 = 2`, then the flash key `0xD9C50000` is stored to `[0xC0000010]`. Bit 24 of `[0xC0000000]` is left set by stage 2's `FLASH_EN` |
| `0x801178`/`0x80117C` | `0x8D2928(0xF8000000)`: Canon's MTD install. The driver's name string `mbm29dl64df` sits at `0x8D2903`, directly before it. That is the part Canon's driver is written for; the fitted part is still unidentified |
| `0x801180`–`0x801248` | only unconditional calls and moves (no branch, no `pc` load) up to `bl 0x8012B4` → `bl 0x801624`, the FIR check. The MTD is therefore installed whenever the error dialog is reached |
| `0x806330`, `0x806358`–`0x806390`, `0x806398` | case 2: `{0x61,2}`; `0x8022A8(0xF8000000, -1)`; update; `0x8022A8(0xF8000000, 0)`; `{0x61,3}` |
| `0x8022A8` | block RMW: `0x8CD080` device lookup (`0x8022CC`), `0x8CCF50` geometry (`0x8022E8`), walks the `{offset, size}` table to the block, allocates a buffer, copies the block, stores the word (`0x802390`), erases (`0x8CCDE0`, `0x802398`), programs (`0x8CCCDC`, `0x8023C0`) unless the erase failed, frees, and returns rc (`5` without a buffer) |
| `0x8C2BEC(0x1000000, 0x8000000)` at `0x801104` | heap partition the RMW buffer comes from (used through the uncached alias `\|0x10000000`) |
| `0x806280` | case-7 jump-table word (`0x806420`), the only reference to Canon's relay |

The emulation runs this code from Canon's image and does not model it. Canon's driver returns
rc `0x1B` on a DQ5 timeout or a failed program, and stops at the first failing halfword (EN6).

## 5. Offline verification (`tools/bootflag_fir.py`)

The flasher is booted in Unicorn as the camera boots it. The emulation starts at entry
`0x800030`, then runs usrRoot's memInit, Canon's heap partition and task library, Canon's MTD
install, and Canon's `CreateTask` of the message task with its real 4 KB stack. Keys go through
Canon's MPU dispatcher and key callback (`mpu_post`), then `sl_msg7`, then Canon's case 7. Every
key's posts must equal Canon's standalone relay. Flash is the gated NOR model of
`recovery_payloads_check` (write gate, DQ5, incomplete erase, silent misses, power cuts).
An independent host model of the decision and arming logic predicts every screen and every
write, and the emulator must match it after each key.

| Check | Result |
|---|---|
| EN1 container | 6 flasher bytes changed (words `0x801C60`, `0x806280` only); round trip, checksum, ModelID; FIR check → error dialog |
| EN2 anchors | §4; control: a flasher with the install call removed is rejected |
| EN3 decision | 7 precondition cases and 3 changed-before-write cases (word 3, a rest byte, the geometry) equal the host model; refusals and `ALREADY` make 0 flash writes; a non-zero clear flag and a non-zero disarmed marker are written and kept |
| EN4 write | exactly one `0x8022A8(0xF8000004, 0xFFFFFFFF)`, rc 0; Canon's driver: erase sector 0, then 4096 halfword programs in order; result `{0, -1, -1, -1}`; rest and sectors 1–7 byte-identical; 0 ungated and 0 stray flash writes; bootloader model: card-less `FLAGGED_STOCK`, marked card `CARD_BOOT`; a real cut after the erase stops inside the RMW with the replayed state `{-1, -1, -1, -1}` |
| EN5 arming | 8 sequences write nothing: first-key SET, SET on pages 0/1, one SET, SET–dial–SET (QCD, Main Dial, other key), keys without events. 5 sequences write exactly once, including CCW wrap, multi-detent and after DONE. 0 flash reads before the first key event and in any draw; the first event reads 2,049 words |
| EN6 failures | incomplete erase in word 1 (rc `1B`, `STOCK`), incomplete erase in the rest (rc `1B`, flag set), DQ5 on word 0 (rc `1B`, erased sector), DQ5 on the rest (rc `1B`, flag set), silent miss in word 0 (rc 0), silent miss in the rest (rc 0): all `WRITE FAILED`; each state's exit runs (§6) |
| EN7 tears | 87 torn states (before the erase; any mix of old, partial and erased words inside the erase; each program with partial values) in 8 decision classes; 5 card exits run end to end with the built recovery images; the only class without a card exit is `{marker -1, flag ≠ -1, RAM-exec -1}` |
| EN8 confinement | 32 machines: blob code writes only its stack and itself; flash is written only inside `0x8022A8`; no forbidden instruction; every glyph exists and fits. Message-task stack peak **332 of 4,084 B** on Canon's own task; the blob adds 40 B over Canon's own case-2 RMW call |
| controls | **17/17 rejected**: 15 source mutations (each precondition removed; no re-read; one SET writes; dial does not disarm; SET on every page; flash read before a key; second write after DONE; wrong word; word 0, rest or rc not verified) and 2 packaging mutations |

Artifacts (`tools/qual_package.sh`, two independent builds identical):

| Artifact | Size | SHA-256 |
|---|---|---|
| blob `bootflag.bin` | 2,384 B | `704acb706f7527a479ccbe9c144abe1d01ecbc719c49fbede9fca1e7504203f7` |
| `bootflag.elf` | — | `f06eaa0d23724c69e03c06377fbef731e3996d5af1013b4b6db7e6b2f7412142` |
| **`30D00107.FIR`** | 1,069,904 B | **`64bb6cd9bcebfcd19811c68e624b7d0b609de3522c96d207fa577fceda0ded66`** |

Static stack (`-fstack-usage`): `sl_input_event` 32 B, `word_line` 24 B, `mtd_ok` 16 B,
`sl_text_line` 56 B.

```
OUT=<dir> bash payload/text/build_bootflag.sh
python3 -I tools/bootflag_fir.py <30d00106.fir> <30d106.dec> <dir>/bootflag.bin \
    <30D_F87F0000_64K.bin> <out>/30D00107.FIR          # [--no-controls]
ART=<artifacts> bash tools/qual_package.sh <out dir>    # every candidate + SHA256SUMS
```

Environment: WSL Ubuntu 24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7,
arm-none-eabi-gcc 13.2.1 (13.2.rel1-2), GNU ld 2.42.

## 6. Failure and power-loss exits

### 6.1 Classes (EN6, EN7)

A state is classified by which of words 0–2 read `-1` (`1`) or not (`0`). The bootloader model
(`dflags_check.outcome`) gives the card-less outcome and the outcome with a marked card.

| Marker, flag, RAM-exec | Card-less power-on | Marked card | Exit | Image |
|---|---|---|---|---|
| `0 1 1` | `FLAGGED_STOCK` | `CARD_BOOT` | **done**: the flag is set | — |
| `0 0 1` | `STOCK` | `STOCK` | nothing effective was written; a retry is possible after a report | — |
| `1 1 1` | update mode | `CARD_BOOT` | disarm the marker | **R2** `disarm_marker` |
| `0 0 0`, `0 1 0`, `1 0 0`, `1 1 0` | `RAM_EXEC` (dark) | `CARD_BOOT` | repair | **R1** `repair_ramexec` |
| `1 0 1` | update mode | update mode | Canon's FIR as the only FIR on the card | **R0** (B-R2) |

R1 and R2 both end in flagged stock `{0, -1, -1, -1}`, which is Q2's goal state. A later revert
to pristine stock is `C` (`clear_bootflag`, 0 erases).

### 6.2 What can lead where

- The write's normal failures (EN6) land in `0 1 1`, `0 0 1` or `1 1 1`.
- A power loss after the erase and before the first program lands in `1 1 1`. This is the
  class the new erase-free `disarm_marker` exists for. `repair_ramexec` refuses it, because its
  RAM-exec word is `-1`.
- A power loss inside the erase can land in any class, because NOR erase pre-programs cells to
  0 (`[DOC]`, family behaviour; R-62).

### 6.3 Residual

`1 0 1` (marker armed, flag clear) cannot be reached through a card: stage 1 checks the card
only when the flag is `-1` or the RAM-exec word is not. It occurs only for a power loss *inside*
the erase that leaves the marker erased and the flag cell not. The same erase window exists in
the launch that precedes every FIR, including this one (R-62). Q2 therefore crosses two such
windows: the launch, and the enabler's own erase. Both were accepted with the bootflag change.
The way back is Canon's update mode with R0, which needs the MPU's acknowledgement (B-R2).

## 7. Recovery and follow-on artifacts

Built by `tools/qual_package.sh`. Each card image is a 64 MiB FAT16 image with the
`EOS_DEVELOP`/`BOOTDISK` markers, holding the payload as `AUTOEXEC.BIN` (`autoload_card.py`,
32 checks), and is written raw to a CF card on a PC.

| Id | Purpose | Payload SHA-256 | Card image SHA-256 |
|---|---|---|---|
| R0 | Canon recovery: a plain card with only `30D00106.FIR` | `1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722` (Canon) | — |
| R1 | RAM-exec repair (RP4) | `82072183ac47e4e07607382a3f277dab35716c263d6dbf45fe02047d82791875` | `c884cd2838f8b824c88f51fadd548a6a0a1d9b444db3cacec4b5217bf8df4746` |
| R2 | erased-sector marker disarm (RP6, new) | `25799d5d4bb798c934b77e65a66295ca4c5cba87a4f2e76e65f26af985e35f8f` | `c649d2af21275d131a59ed5a9a2f87c345f40b94c1d07fa3780f23b63602be30` |
| C | erase-free revert to stock (RP5) | `73bd05a1e5f262f894df8e52fce7c730ea6d9619e69709a5640a5071b8fd83cc` | `393aeed87bb38e44cef6b2fdd5cba64abcf738ffc1e589a4d8fb9586fcfec12f` |

`disarm_marker` (500 B; ELF `6259bca2…f7b7`; DTCM stack peak 56 B) programs the marker word
`[0xF8000000]` from `-1` to `0` with two `1 → 0` halfword programs through the resident stage-2
unlock-bypass primitives. These are the same calls as `clear_bootflag`, with 0 erases. It
refuses with 0 writes unless words 0–2 are all `-1` and the stage-2 fingerprint matches. Every
power-loss cut leaves the state unchanged (run it again) or flagged stock. Use it only after a
Q2 session: after an interrupted *official* update, the armed marker is Canon's way back.

## 8. Operator sheet (hand-off: prepared, not executed)

The common rules of `docs/NATIVE_STARTUP_REVIEW_30D.md` §8 apply.

### 8.1 Materials
With a single CF card, every card below is written on demand from the PC
(`docs/QUALIFICATION_SINGLE_CARD_30D.md` §4, §6; residual R-81).

- The camera, set to firmware 1.0.6, read from Canon's menu.
- The AC adapter, or a freshly charged battery.
- **Q2 card:** a camera-formatted plain CF card holding only `30D00107.FIR` (`64bb6cd9…ded66`,
  checked with `sha256sum` before copying).
- **R0 card:** a plain card holding only Canon's `30D00106.FIR` (`1108426e…3722`).
- **R1 and R2 cards:** the two images written raw to two further CF cards, with their hashes
  checked after writing. Alternatively, keep a PC and card reader at hand to write them on demand.
- The D-FLAGS-0 card from Q1.
- A video camera recording the rear LCD and the CF lamp from the first power-on.

### 8.2 Before the session
1. Q1 is recorded with the result **stock boot**. If Q1 showed no UI response, stop: Q2 is
   skipped.
2. Confirm aloud, on the video, three things:
   - the bootflag change is authorized as the one intended persistent change;
   - the launch's and the write's erase windows are accepted (§6.3);
   - the camera stays on the adapter or a full battery throughout.
3. Do one card-less power-on: Canon boots and MENU responds. Then use the power switch to turn
   it off.

### 8.3 Session
1. Insert the Q2 card. Power on, then MENU → *Firmware update* → OK.
   - From OK until the dialog box appears, Canon rewrites sector 0 (R-62). Do not remove power
     or the card in this period.
2. The box shows `Q2 BOOTFLAG ENABLER 1` / `SET: READ SECTOR 0` / `NOTHING WRITTEN`. Stop
   (§8.5) if the box shows anything else, including Canon's own error text.
3. Press **SET** once. This reads; nothing is written. Photograph page `00`. Turn the QCD one
   detent clockwise and photograph page `01`. Turn it once more and photograph page `02`.
4. Expected on a stock body:
   - page `00`: `W0 00000000 W1 00000000` / `W2 FFFFFFFF W3 FFFFFFFF`;
   - page `01`: `REST USED 0000`;
   - page `02`: `CLEAR: SET TWICE WRITES`.

   If page `02` shows `ALREADY SET` or `REFUSED`, stop (§8.5).
5. On page `02`, press **SET**. The line becomes `ARMED: SET WRITES`. To abort, turn the QCD;
   nothing is written. Press **SET** again to write. Then do not touch any control, the card
   door or the power switch until the line changes. The duration is unmeasured; an estimate
   from NOR sector-erase times is under a few seconds.
6. Expected: `BOOTFLAG SET: VERIFIED` / `WHY 00 RC 00000000`. Turn the QCD to page `00`:
   `W1 FFFFFFFF`, with W0, W2 and W3 as in step 4. Photograph pages `00` and `02`.
7. Power off with the power switch. Remove the Q2 card.

### 8.4 Acceptance (fixed before any result)
**Pass** needs all of the following:
- (a) step 4 as expected;
- (b) step 6 as expected;
- (c) the power switch shuts the camera down;
- (d) a card-less power-on boots Canon: MENU responds and one frame is shot and saved;
- (e) a Q1 re-run with the D-FLAGS-0 card gives **no UI response**, with the battery pulled
  within 15 s, followed by a card-less stock boot. This shows the flag is set *and* that this
  body accepts the markers, which Q1 alone could not show.

Measure: the time from the second SET to the result line (from the video).

**Stop and report** on any of these:
- any screen other than §8.3's;
- `ALREADY SET` (Q1's stock boot then means that this body did not accept the markers, so route
  B is blocked);
- `REFUSED` (record the WHY code);
- `WRITE FAILED` (§8.5);
- no stock boot in (d);
- a UI response in (e).

Q3 runs only after a pass.

### 8.5 After a failure or a power loss
**The words are visible** (`WRITE FAILED`, page `00`):

| Page `00` reads | Class | Action |
|---|---|---|
| W1 `FFFFFFFF`, W0 and W2 not both `FFFFFFFF` | flag set | power off; criteria (d) and (e) decide |
| W1 not `FFFFFFFF`, W0 not `FFFFFFFF`, W2 `FFFFFFFF` | nothing effective | power off; card-less stock boot expected; report before any retry |
| W0, W1, W2 all `FFFFFFFF` | erased sector | power off; R2 card in; power on |
| W2 not `FFFFFFFF` | RAM-exec | power off; R1 card in; power on |
| W0 `FFFFFFFF`, W1 not, W2 `FFFFFFFF` | residual | power off; R0 card in; power on (Canon's update) |

**The words are not visible** (power lost during the write):
1. Do a card-less power-on. If Canon boots, the class is flag set or nothing effective; the Q1
   re-run (e) tells which.
2. If Canon does not boot: battery out. Insert R1, power on and watch the CF lamp for 10 s.
3. Then battery out, R2, the same.
4. Then R0.

Each image writes only in its own class and refuses with 0 writes in every other class (RP4,
RP6). R0 in a RAM-exec state jumps to RAM and writes nothing. After each step, remove the card
and do a card-less power-on. A Canon boot ends the ladder.

Read the lamp only as a hint. Steady ON after the card access means a refusal or failure. The
decision is the next card-less boot (R-77).

### 8.6 What to send back
- the video;
- the photographs of pages `00`–`02` before and after;
- the measured time;
- the outcome of (c)–(e);
- for any stop, the step and the exact text shown.

## 9. Self-review (AGENTS.md checklist, M1 and M4)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions | **Pass, scoped.** The flasher facts come from Canon's 1.0.6 flasher, and the decision model from this body's bootloader window. The NOR erase pre-program and the sector timings are `[DOC]` family behaviour, labelled. The MPU's behaviour during the write is **deferred as R-80** |
| 2 | Addresses traced | **Pass.** §4 and `RESEARCH.md` §4w; `bootflag_fir.py` EN2 re-reads them on every run, with a control |
| 3 | Related-model carry-over | **Pass.** None |
| 4 | Performance | **Pass.** No timing claim; the write duration is measured in §8.4 |
| 5 | Reversibility and brick safety (M4) | **Pass, with residual.** The write is reversible with `C` (0 erases, RP5). Every power-loss class has an exit, run end to end, except `1 0 1`, which needs R0 and B-R2 (R-62's class). The write is Canon's own routine, and nothing in the FIR can write twice |
| 6 | Real behaviour, controls | **Pass, scoped.** Canon's real flasher code runs for boot, MTD, dispatcher, case 7 and the RMW; flash and MPU are models. 17/17 controls, and a control for EN2. `[EMU]` only |
| 7 | Tags | **Pass.** `[SRC]` `[RE]` `[EMU]` `[HOST]` `[DOC]`. No `[EXEC]` claim |

## 10. Limits

- Unicorn models no cache, interrupt, timer or DMA. The RMW's interrupt lock and the GUI's
  redraw are not timed. `WRITING: DO NOT TOUCH` may not be drawn before the write completes.
- The NOR model is command-level: operations complete at once; DQ5, incomplete erase, silent
  misses and cuts are injected, not physical.
- The MPU is not modelled beyond Canon's dispatcher (R-80).
- The board ID is synthetic; it is shown, not used.
- The read-back after the write assumes `0xF8000000` is uncached in the flasher. This is an
  inference, not a trace of the flasher's PU setup: Canon's driver polls the part's status
  through the same base that the MTD lookup returns. If it were cached, the failure would be a
  false `WRITE FAILED` showing the old words, not a false `VERIFIED`. §8.4 (e) decides
  independently.
- The launch rewrite (DF1) is taken from `dflags_check`, not re-emulated here.
