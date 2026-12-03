# Physical qualification package: Q1–Q4 and the recovery cards (EOS 30D, fw 1.0.6)

Prepared 2026-12-02 on `platform/q2-bootflag-fir-c4e1`, from `a5430bf`. Offline only:
- nothing here was run on a camera, written to a card or deployed;
- physical execution is the user's, from the sheets;
- both release gates stay `WITHHELD`.

This package fixes every candidate's artifact, hash, acceptance criteria and readiness verdict
before any result exists. The ladder and its common rules are in
`docs/NATIVE_STARTUP_REVIEW_30D.md` §8.

## 1. Verdicts

| Id | Candidate | Artifact (SHA-256) | Persistent writes | Runs when | Verdict |
|---|---|---|---|---|---|
| Q1 | D-FLAGS-0 diagnostic | card `22d5f55cb38660617fcb0775996af18018f9356dd16ab82dbd5740514f431669` | none | first | **GO** (`docs/Q1_DFLAGS0_READINESS_30D.md`) |
| Q2 | bootflag enabler | `30D00107.FIR` `64bb6cd9bcebfcd19811c68e624b7d0b609de3522c96d207fa577fceda0ded66` | one Canon RMW of sector 0 (M4, authorized by the user's acceptance of the bootflag change) | only if Q1 shows a stock boot | **GO, conditional on Q1**: skipped if the flag is already set (`docs/Q2_BOOTFLAG_ENABLER_30D.md`) |
| R0 | Canon recovery | `30D00106.FIR` `1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722` on a plain card | Canon's update | only in the `1 0 1` class (Q2 §8.5) | **READY, recovery only** (B-R2 open) |
| R1 | RAM-exec repair | card `c884cd2838f8b824c88f51fadd548a6a0a1d9b444db3cacec4b5217bf8df4746` (payload `82072183…1875`) | M4: one sector-0 erase + 8 programs, only in a RAM-exec state | only from Q2 §8.5 | **READY, recovery only** |
| R2 | erased-sector marker disarm | card `c649d2af21275d131a59ed5a9a2f87c345f40b94c1d07fa3780f23b63602be30` (payload `25799d5d…5f8f`) | M4: 2 halfword programs, 0 erases, only in the `1 1 1` state | only from Q2 §8.5 | **READY, recovery only** |
| C | erase-free revert to stock | card `393aeed87bb38e44cef6b2fdd5cba64abcf738ffc1e589a4d8fb9586fcfec12f` (payload `73bd05a1…83cc`) | M4: 2 halfword programs, 0 erases | only on the user's decision to revert | **READY, not part of the ladder** |
| Q3 | route-B passthrough | card `19380792e896db77833616ef4c64b2ef21d901ba9d62a7a073d416fce633a19b` (payload `e4142c40…9b3b`) | none | flag set: Q2 pass, or Q1 no UI response | **GO after the flag is evidenced set** (§4) |
| Q4 | native runtime at `WAIT_CANON` | card `c1134ea76ddacb7829335e1fbe8ee3f8d2faeab3bd5bea640c830fcec6465a85` (payload `345a66ffe36cb06f734d3ee97c01d263471abbfd1df444d18c92f9ec5ca05a56`) | none | Q3 passed | **GO after Q3 passes** (§5) |

Each stage is a separate session. A stop rule ends the session. A rerun after a stop needs a new
review. Q4 is a qualification run, not a release: the autoload gate stays `WITHHELD`, with
`deployable: False`.

```
Q1 ── no UI response (flag set) ─────────────────────► Q3 ──► Q4
 └─── stock boot ──► Q2 ── pass ──────────────────────► Q3
                      └── failure/power loss ──► R1 / R2 / R0 (Q2 §8.5)
C: only to revert to stock, on the user's decision.
```

## 2. Card preparation (PC, any candidate)

With a single CF card, follow `docs/QUALIFICATION_SINGLE_CARD_30D.md` instead of one card per
Id. It keeps every card state on the PC, adds the backup and the read-back rule, and lists what
one card cannot provide (R-81).

1. Check the image's SHA-256 against §1.
2. Write the 64 MiB image raw to a dedicated CF card. Use the whole device, not a partition.
3. Read back the first 67,108,864 bytes. The SHA-256 must equal the image's. For Q1,
   `tools/autoload_card.py check-dflags0-card --stage before` also applies.
4. Label the card with its Id. Never leave a marked card without an image in the camera (R-76,
   R-79).

For Q2 and R0, the FIR goes onto a camera-formatted plain card as the only file in the root.

## 3. Common rules (all sessions)

- Use the AC adapter or a fresh battery.
- Record video of the rear LCD and the CF lamp from power-on.
- Read firmware 1.0.6 from Canon's menu before the session.
- Do one card-less stock power-on before the session.
- Power off with the power switch.
- If the camera is unresponsive, pull the battery within 15 s.
- Send back the video and the measurements.

## 4. Q3: route-B passthrough (M1 review and sheet)

**What it is.** `payload/recovery/passthrough/passthrough.S`, 216 B, read-only. It:
- replays mode 1's CF power-down (`0x101CA8`);
- checks four 1.0.6 ROM words;
- jumps to the unmodified ROM at `0xFF810000`.

On a mismatch it lights the CF lamp and halts without entering the ROM. It uses no SL runtime,
reserve, clone or task. Evidence (RP3, `[EMU]`): mode 6 → `0x00800000` → `0xFF810000` matches
Canon's own flag-set stock fallback at `usrInit` (`c1 0xC005107D`, `sp 0x1900`,
`r0 0xC0000000`, the same 4 I/O writes, 0 CP15 writes, 0 coherence violations, 0 flash writes).
There are 4/4 ROM-mismatch refusals and 3/3 controls.

**Prerequisite.** The flag is evidenced set: either Q2 passed (including Q2 §8.4 (e)), or Q1
showed no UI response.

**Session.**
1. Baseline: card-less power-on to first shot, 5 runs (stopwatch from the video).
2. Insert the Q3 card. Power on. Canon should come up as usual: MENU responds; shoot and save 5
   JPEG frames; open playback and one menu.
3. Power off with the switch. Repeat step 2 four more times, measuring power-on to first shot.
4. Remove the card. Power on: stock boot.
5. PC: `AUTOEXEC.BIN` on the card has the SHA-256 of `passthrough.bin`. The root holds only
   `AUTOEXEC.BIN` and Canon's `DCIM`/`MISC`. The 5 frames open.

**Pass:** steps 2–5 as stated. **Stop:**
- blank or frozen LCD (no MENU response within 10 s): battery pull, record;
- a steady CF lamp with a blank LCD (the passthrough refused: record the lamp, battery pull);
- any Canon error screen;
- any change outside `DCIM`/`MISC`;
- no stock boot without the card.

**Measure:** the median power-on to first shot, with the card against without it. **New
observable:** whether the lamp bit is visible after stage 2's mode 6. It appears only on a
refusal (`docs/RECOVERY_PAYLOADS_30D.md` §8).

**Establishes:** the first route-B `[EXEC]`; the loader leg that R1 and R2 rely on; the stock
fallback edge on the camera.

## 5. Q4: native runtime at `WAIT_CANON` (M1 review and sheet)

**What it is.** `payload/autoload` (`sl_autoload.bin`, 4,008 B, footprint 5,788 B), the
reconciled entry (R-63), reviewed in `docs/NATIVE_STARTUP_REVIEW_30D.md`. It does the following:
- relocates itself to the 8 KB reserve;
- replays Canon's cold path;
- runs Canon's `usrRoot` unchanged;
- creates `SilverLantern` (priority 30, 4 KB);
- waits for Canon (`WAIT_CANON`) with no display, input, file or arena call.

Rerun here:
- `loader_contract_check` LC1–LC8 PASS;
- `payload/autoload/check.sh`: 6 load bases with controls, the card, and the gate withheld with
  its 7 controls;
- `payload/startup/check.sh` PASS;
- the image hash is unchanged.

**Prerequisite:** Q3 passed.

**Session:** as Q3, with the Q4 card, and also:
- watch the CF lamp from Canon's first screen;
- record the time from Canon's screen to the blink.

**Pass** (Q3's criteria, plus):
- **exactly one CF-lamp blink** after Canon's screen comes up;
- median power-on to first shot ≤ Q3's median + 0.5 s. This is a chosen bound, not a derived
  one.

**Stop:**
- a steady lamp (a refusal: record, stop);
- two blinks;
- no blink within 10 s of Canon's screen;
- any freeze;
- any behaviour Q3 did not show.

**Establishes:** `[EXEC]` for the runtime's entry, the `usrInit` clone, task creation and the
reconciled entry state. It establishes no `[FEAT]` claim and changes neither gate.

## 6. Reproduce

```
ART=<dir with 30d00106.fir, 30d106.dec, 30D_F87F0000_64K.bin, item1_MAIN_FIRMWARE.bin> \
    bash tools/qual_package.sh <out dir>        # builds and verifies all of §1, writes SHA256SUMS
```

Two independent runs gave identical `SHA256SUMS`, for every card, FIR and payload in §1. The
second run was in a separate output directory and a separate process. Environment: WSL Ubuntu
24.04, Python 3.12.3, unicorn 2.1.4, capstone 5.0.7, arm-none-eabi-gcc 13.2.1 (13.2.rel1-2).

## 7. Self-review (AGENTS.md checklist, M1 for Q3 and Q4)

| # | Item | Result |
|---|---|---|
| 1 | Hardware assumptions | **Pass, scoped.** The ROM words, mode 1's exit, the loader and `usrInit` facts come from this body's bootloader window and the 1.0.6 image. The lamp in stage-2 context and the boot time are Q3/Q4 observables, not claims |
| 2 | Addresses traced | **Pass.** `RESEARCH.md` §4t, §4u, §4v, §4w; rechecked by RP3, LC1–LC8 and the image gates |
| 3 | Related-model carry-over | **Pass.** The card markers and the `0x00800000` base come from this body's bootloader (BL), not from the siblings |
| 4 | Performance | **Pass.** The 0.5 s Q4 bound is a chosen threshold |
| 5 | Reversibility | **Pass.** Q3 and Q4 write no flash. Removing the card returns to a flagged stock boot. C reverts the flag with 0 erases |
| 6 | Real behaviour, controls | **Pass, scoped.** Canon's real bootloader and ROM code run with controls; CF I/O is stubbed: `[EMU]` |
| 7 | Tags | **Pass.** No `[EXEC]`, `[FEAT]` or `[PHOTO]` claim |
