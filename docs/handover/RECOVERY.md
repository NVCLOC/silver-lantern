# Recovery Requirements and Open Questions — Silver Lantern (Canon EOS 30D, fw 1.0.6)

**Scope.** Documentation and offline review only. No firmware was modified, no payload
deployed, no hardware touched, and no subagent was used to produce this file. Every
statement below is tagged with its evidence class per `PROJECT_STATE.md`:
`[SRC] [HOST] [EMU] [EXEC] [FEAT] [PHOTO] [RE] [DOC]`. Where a statement is an
inference rather than a traced fact, it is labelled **(inference)** and, where it
matters for safety, also recorded as an open question.

**Question answered.** Which official recovery mechanisms are documented for this
body, whether they depend on a functioning main firmware, and what is still unknown
about interrupted updates — so that no recovery step is assumed that cannot be
delivered, and no failure mode is treated as "handled" without evidence.

**Companion files.** `RESEARCH.md`, `HARDWARE_MAP.md`, `RISK_REGISTER.md`,
`docs/CF_STARTUP_LOADING.md`, `docs/VOLATILE_COEXISTENCE.md`,
`docs/PHYSICAL_VALIDATION.md`, `docs/SKEPTIC_REVIEW_ISOLATION.md`,
`VERIFICATION.md`.

---

## 1. Summary

- The **only recovery mechanisms with `[EXEC]` evidence on this body** are
  **battery removal** and **re-flashing Canon's official 1.0.6 FIR** through the
  *Firmware update* menu. Both were exercised on 2026-11-30 after volatile
  diagnostic runs.
- **CF card removal is NOT a 30D-confirmed recovery.** It is assumed from
  sibling bodies (5Dc/400D/350D) and is explicitly flagged as untested on the 30D
  (`SKEPTIC_REVIEW_ISOLATION.md` §7/§8). Do not present it to an operator as
  guaranteed.
- **No Silver Lantern code path touches persistent state today** (Route A: FIR
  launch through Canon's error path, nothing written). Recovery from a volatile
  run is therefore "remove battery, remove card, power on" by construction, and
  that construction is the strongest recovery guarantee in the project.
- **The bootflag (`EnableBootDisk`/`DisableBootDisk`) is the one mechanism that
  can leave the camera in a state an official FIR cannot repair.** Its erase block
  size is unknown, it is a whole-block erase+program with a power-loss window, and
  Canon's FIR does not rewrite `0xF8000000–0xF800FFFF` in any traced step.
  It is blocked behind M4 authorization and is not implemented.
- **Interrupted updates are the least-understood failure class.** Canon's 1.0.6
  update erases the main firmware, the bind resource and (twice) the marker/bootflag
  block. It never erases the bootloader and never writes the MPU (*corrected
  2026-12-01*, `docs/FIRMWARE_RECOVERY_ASSESSMENT.md`). Power loss there is a brick
  risk that this project has never tested and has no tool to repair. Whether the
  bootloader re-enters update mode is unknown. The MPU side of the update session is
  inferred, not observed.

---

## 2. Evidence legend used in this file

| Tag | Meaning |
|---|---|
| `[RE]` | reverse-engineering fact traced from the 30D 1.0.6 images |
| `[EMU]` | reproduced under QEMU/firmware emulation |
| `[EXEC]` | demonstrated on a physical EOS 30D |
| `[DOC]` | vendor documentation / manual |
| `[HOST]` | host-side test on a PC |
| **(inference)** | not traced; labelled as such |
| **(untested on 30D)** | evidenced on sibling bodies only |

---

## 3. Official recovery mechanisms (Canon)

These are the mechanisms Canon's own firmware and update procedure provide. None
of them is a Silver Lantern invention; all are either traced (`[RE]`) or
standard vendor procedure (labelled).

### 3.1 Firmware update menu → official Canon FIR re-flash

- **What it is.** Re-running *Firmware update* with Canon's signed `30d00106.fir`.
  Canon's flasher erases the main firmware from `0xF8010000` (94 × 64 KB) and the
  bind resource at `0xF85F0000` (3 × 64 KB), and rewrites the block holding the
  update marker `0xF8000000` and the bootflag twice. The bootloader rewrite
  (`0xF87F0000`, 8 × 8 KB, only if it differs) needs a type-5 item, which 1.0.6
  does not carry (*corrected 2026-12-01*, `FIRMWARE_RECOVERY_ASSESSMENT.md` §2).
- **Depends on functioning main firmware?** **Partially.** The menu entry point
  lives in the main firmware (`[DRV] CheckUpdateFile` `0xFFAAB1C8`, GUI check
  `0xFF86794C`), so a body that cannot boot the main firmware cannot reach it.
  The bootloader itself is the fallback path; whether the 30D bootloader offers
  an update entry without a working main firmware is **not verified** (the
  bootloader is not in our images).
- **30D status.** **`[EXEC]`** — the operator re-flashed official 1.0.6 on this
  body on 2026-11-30 and it restored normal operation.
- **Limits.** It does **not** clear the bootflag: the marker writes copy the flag's
  block and program it back unchanged (`CF_STARTUP_LOADING.md` §2.4, corrected
  2026-12-01). It cannot repair a corrupted bootloader or a lost flash block in the
  first 64 KB. 1.0.6 has no MPU/EEPROM/patch item. The `WriteResource` target is
  still not traced (§8, Q8).
- **Sources.** `HARDWARE_MAP.md` §2; `CF_STARTUP_LOADING.md` §2.4; `VERIFICATION.md`
  (Camera execution).

### 3.2 Battery removal (power cycle)

- **What it is.** Cutting power to the main CPU (and, on this body, ending the
  MPU's update session through its power-off path).
- **Depends on functioning main firmware?** **No.** It is a hardware action; it
  works regardless of firmware state, provided the battery/AC adapter is removable
  and the flash is not mid-write.
- **30D status.** **`[EXEC]`** — confirmed after the diagnostic run and after
  key-log freezes. The camera returned to normal 1.0.6 operation.
- **Limits / caveats.** It does **not** recover from a flash block that was
  mid-erase/program when power was cut (bootflag window, R-18). It also does not
  "undo" a set bootflag: the flag persists across power cycles by design.
- **Sources.** `VERIFICATION.md` (Camera execution); `PHYSICAL_VALIDATION.md`
  §Recovery; `SKEPTIC_REVIEW_ISOLATION.md` §7.

### 3.3 CF card removal

- **What it is.** Removing the CF card so a bootable card cannot be loaded.
- **Depends on functioning main firmware?** **Assumed no** (it is a card-presence
  check in the bootloader, `0xFFFF0000` region), but **unverified on the 30D**.
- **30D status.** **(untested on 30D)** — assumed from 5Dc/400D/350D siblings.
  The Skeptic review explicitly says not to present it as guaranteed
  (`SKEPTIC_REVIEW_ISOLATION.md` lines 272–274).
- **Why it matters.** It is the standard ML "get back to stock" step on sibling
  bodies. On the 30D we have no evidence the bootloader checks card bootability at
  all, and the bootloader is not in our images. Treat as a *possible* extra step,
  never the primary recovery.
- **Sources.** `CF_STARTUP_LOADING.md` §4 (Route B row); `SKEPTIC_REVIEW_ISOLATION.md`.

### 3.4 Power switch (MPU `TERMINATE` → `COM_CMD_SHUT_DOWN`)

- **What it is.** In a hosted SL session (Route A), the power switch sends MPU
  class `0x5C` (TERMINATE); Canon's flasher posts message 5 and sends
  `COM_CMD_SHUT_DOWN` (`0x52`) to the MPU, which powers the camera off.
- **Depends on functioning main firmware?** **No** — this is the flasher/MPU
  path, not the main firmware. But it depends on Canon's flasher remaining the
  session owner (rule S of `transition_audit.py`).
- **30D status.** **`[RE]` + `[EMU]`** (P6/P9): the dispatch logic is traced and
  emulated. **Not recorded on hardware** — whether a hosted session actually
  powers off on the switch without a battery pull is the one open hardware
  observation in `VOLATILE_COEXISTENCE.md` §8.
- **Sources.** `VOLATILE_COEXISTENCE.md` §2 (P5, P6, P9); `HARDWARE_MAP.md`
  §Firmware-update session.

### 3.5 `DisableBootDisk` routine (ROM event procedure)

- **What it is.** Canon's own routine at `0xFF9374AC`, the counterpart of
  `EnableBootDisk` `0xFF9373C8`. Same shape: copy the block containing
  `0xF8000004` to RAM, set the flag word to `0`, erase the whole block, program
  it back.
- **Depends on functioning main firmware?** **Yes, to invoke it as an event
  procedure** (it is reached through `RegisterEventProcedure`/the event-proc hub
  in the main firmware). A body that cannot boot the main firmware cannot call it.
- **30D status.** Routine exists and its shape is traced (`[RE]`), but **its
  effect on boot is unverified** (`CF_STARTUP_LOADING.md` §4: "Routine `[RE]`;
  effect on boot unverified"). It is itself a whole-block erase/program, so it
  carries the same power-loss window as enabling.
- **Sources.** `HARDWARE_MAP.md` §3; `CF_STARTUP_LOADING.md` §2.2, §4.

### 3.6 Official Canon firmware-update warnings (power loss during update)

- **What it is.** Canon's update UI warns against interrupting an update.
- **Depends on functioning main firmware?** **Yes** — the warning is shown by the
  main firmware's update UI.
- **30D status.** **Not verified in this repository.** No Canon manual text is
  quoted here; the claim rests on the standard EOS update procedure (general
  knowledge) plus the traced fact that Canon's flasher erases the main firmware
  and bootloader, which makes an interruption destructive by construction.
  Labelled as **(inference)** for the warning itself; the erase behaviour is
  `[RE]`.
- **Sources.** `CF_STARTUP_LOADING.md` §2.4, §3 (row "During an official Canon
  FIR update").

---

## 4. Silver Lantern recovery mechanisms (project)

### 4.1 Route A — volatile FIR launch (current, working)

- **Mechanism.** User runs *Firmware update* → our FIR runs in Canon's flasher
  (error path) → nothing persistent is written → session ends by power off →
  next power-on is stock 1.0.6.
- **Depends on functioning main firmware?** **Yes, to start it** (the menu is a
  main-firmware UI). Once launched, the flasher owns the session.
- **30D status.** **`[EXEC]`** — diagnostic payload ran; battery pull recovered;
  no persistent change. SL text and SL input (message-task build) also ran and
  recovered.
- **Recovery steps (confirmed).**
  1. Remove battery (or AC adapter) → power off.
  2. Remove the CF card (so the next boot has no FIR).
  3. Reinsert battery, power on → stock 1.0.6.
  4. If the body still misbehaves: re-flash official Canon 1.0.6 FIR via the
     *Firmware update* menu (`[EXEC]`).
- **Worst case.** A hang (e.g. R-16 redraw context) — recovered by battery
  pull. No flash/NVRAM/bootflag path exists in these builds, so no brick is
  reachable.
- **Sources.** `PHYSICAL_VALIDATION.md` §Recovery; `SKEPTIC_REVIEW_ISOLATION.md`
  §4; `VERIFICATION.md`.

### 4.2 Warm restart (Route D) — failed, not a recovery path

- **Mechanism (historical).** FIR replaced Canon's flasher and restarted the main
  firmware inside the open update session.
- **Depends on functioning main firmware?** **Yes** — it *is* the main firmware
  being restarted.
- **30D status.** **Failed** (`[EXEC]` failed): three tests (A, A2, S-DRAW0)
  and the resident cache-hook build did not reach normal operation. Cause
  established (`[RE]`/`[EMU]`): the main firmware was started inside an
  MPU-supervised session that Canon's code ends only by power-off. No Canon-defined
  resume exists.
- **Recovery.** Battery pull only. There is no "resume" step.
- **Sources.** `RUNTIME_FAILURE_DIAGNOSIS.md`; `VOLATILE_COEXISTENCE.md` §3;
  `RISK_REGISTER.md` R-14.

### 4.3 Resident cache-hook (Route E) — crashed, not a recovery path

- **Mechanism (design only).** Hook `0xFF811328` in Canon's normal boot via
  locked I-cache, run as a guest.
- **Depends on functioning main firmware?** **Yes** — it runs inside Canon's
  boot.
- **30D status.** Crashed on 2026-11-30 (no lamp, no boot, battery pull). Cause
  **not diagnosed** (D1–D5 in `VOLATILE_COEXISTENCE.md` §3). Blocked behind
  cache-lock verification and M4.
- **Recovery.** Battery pull. The build writes nothing persistent (rule F/M), so
  no brick is reachable, but the cache-hook path itself is not functional.
- **Sources.** `CACHE_HOOK_DESIGN.md`; `VOLATILE_COEXISTENCE.md` §3; `RISK_REGISTER.md`
  R-21.

### 4.4 Bootflag autoload (Route B) — blocked, highest-risk recovery

- **Mechanism.** Set `0xF8000004` so the bootloader loads `AUTOEXEC.BIN` from a
  bootable CF card at every power-on. Reversible in principle via
  `DisableBootDisk`.
- **Depends on functioning main firmware?** **Yes, to invoke the enabler** (it is
  an event procedure in the main firmware). **No, once set** — the bootloader
  acts on the flag before the main firmware runs, which is exactly why a wrong
  flag can brick.
- **30D status.** **Blocked** (R-01, M4). The routine's shape is traced (`[RE]`);
  the bootloader side (`0xFFFF0000`/`0xF87F0000`) is **not** in our images and is
  unverified (B2). No flag has ever been written on this body.
- **Recovery implications (the reason it is blocked).**
  - `EnableBootDisk`/`DisableBootDisk` copy the whole block containing
    `0xF8000004`, erase it, and program it back. Power loss in that window loses
    the block; erased flash reads `0xFFFFFFFF` = **enabled** (fails open).
  - An interrupted *disable* therefore leaves autoload **on**.
  - The block size is run-time (`*0xE0B8`); whether it also covers board
    adjustment data at `0xF8002000` and the ROM-manager regions at
    `0xF8004000`/`0xF8008000` is unknown. If it does, an interrupted write loses
    calibration/manager data that no traced Canon update path restores.
  - Canon's 1.0.6 FIR rewrites the flag's block only to set and clear the update
    marker, copying the flag unchanged, so **re-flashing Canon's FIR does not clear
    the flag** and does not restore the first 64 KB (corrected 2026-12-01).
- **Sources.** `CF_STARTUP_LOADING.md` §2.2–§2.4, §3, §5; `RISK_REGISTER.md`
  R-18, R-01; `HARDWARE_MAP.md` §3.

---

## 5. Recovery requirements matrix

Columns: **Scenario** | **Recovery mechanism** | **Depends on functioning main firmware?** | **30D status** | **Evidence** | **Notes / source**

| Scenario | Recovery mechanism | Depends on main fw? | 30D status | Evidence | Notes |
|---|---|---|---|---|---|
| Volatile FIR run hangs (diagnostic, SL text, SL input) | Battery removal → power on | No | Confirmed | `[EXEC]` | Primary recovery; camera returns to 1.0.6. `PHYSICAL_VALIDATION.md` |
| Volatile FIR run hangs | Remove CF card, then power on | Assumed no (bootloader) | **Untested on 30D** | (siblings) | Secondary step only; not guaranteed. `SKEPTIC_REVIEW_ISOLATION.md` |
| Volatile FIR run hangs | Re-flash official Canon 1.0.6 FIR | Yes (menu) | Confirmed | `[EXEC]` | Fallback if battery pull alone does not restore. |
| Hosted SL session (Route A) ends | Power switch → MPU `TERMINATE` | No (flasher/MPU) | Predicted, not recorded | `[RE]`+`[EMU]` | §3.4; hardware observation still open (VOLATILE_COEXISTENCE §8). |
| Warm-restart failure (A/A2/S-DRAW0) | Battery removal only | n/a (already failed) | Confirmed | `[EXEC]` failed | No Canon-defined resume; no toggle-back exists. R-14 |
| Resident cache-hook crash | Battery removal | No | Confirmed | `[EXEC]` failed | Writes nothing persistent; cause undiagnosed. R-21 |
| Bootflag set, card present, stuck in autoload loop | `DisableBootDisk` (event proc) | Yes (to invoke) | Routine traced, effect unverified | `[RE]` | Carries same erase/program window. Not available if main fw won't boot. |
| Bootflag set, main fw won't boot | None available in-repo | — | **No recovery defined** | — | This is the M4 blocker. Bootloader side unverified (B2). |
| Bootflag write interrupted by power loss | None — block lost/partial | — | **Not recoverable by traced means** | `[RE]` | Erased = enabled (fails open). R-18, R-01 |
| Board-adjustment data lost (if block shared) | None in-repo | — | **Not recoverable by traced means** | (inference) | Block size unknown; Canon FIR does not cover the region. |
| Official Canon FIR update interrupted | Re-flash from the card, if the bootloader enters update mode | No (bootloader + MPU) | **Never tested on 30D** | `[RE]` preconditions; entry inferred | 1.0.6 leaves the bootloader and the MPU intact, and the marker stays armed. The bootloader's reaction and the MPU ack are unknown. `FIRMWARE_RECOVERY_ASSESSMENT.md` §1 |
| Wrong firmware / identity-gate failure | Nothing ran; remove battery + card | No | Confirmed | `[EXEC]` | Gate fails safe; fingerprint is the protection. M0 |
| Fingerprint passes but addresses wrong | Diagnostic reports; battery pull | No | Mitigated by design | `[RE]` | R-02; gate is code-word based, not ModelID string. |

**Reading of the matrix.** Every row whose "30D status" is "Confirmed" has `[EXEC]`
evidence. Rows marked "Untested"/"Predicted"/"Not recoverable" are the material
gaps; they are the subject of §8.

---

## 6. What depends on a functioning main firmware

A functioning (bootable) main firmware is required for:

1. **The Firmware update menu** — the only delivery channel for any FIR, ours or
   Canon's (`[DRV] CheckUpdateFile`, GUI check). Without it, no re-flash is
   reachable through the documented UI.
2. **`EnableBootDisk`/`DisableBootDisk`** — event procedures in the main
   firmware. The bootflag cannot be toggled from a body that will not boot 1.0.6.
3. **Identity/fingerprint gating** — our payloads verify 4 ROM words before
   running; the gate itself runs inside the flasher, but the decision to launch
   the update is a main-firmware menu action.
4. **Canon's update warning UI** — if the body cannot boot, the operator never
   sees the "do not power off" prompt.

A functioning main firmware is **not** required for:

1. **Battery removal** — hardware action.
2. **The bootloader's card/bootflag handling** — happens before the main firmware
   runs (inferred; bootloader not in our images).
3. **Route A's exit** — the flasher/MPU power-off path runs after the main
   firmware has already handed off to the flasher.

**Consequence.** The bootflag is the only mechanism that can make a body
*unable* to reach its own recovery menu, and it is the one mechanism whose
recovery is undefined on the 30D. That asymmetry is why R-01/R-18 and the M4
gate exist.

---

## 7. What is known about interrupted updates

### 7.1 Volatile (Route A) interrupted — known-safe

- Route A writes nothing persistent (`[RE]`: store audit of `sl_diag.elf`;
  `transition_audit.py` rules F and M). An interruption at any point leaves flash,
  NVRAM and the bootflag untouched.
- Recovery is battery removal + remove card + power on (`[EXEC]`).
- The only residual risk is a Canon-side "update in progress" flag set by the
  bootloader before it jumps to the flasher; whether Canon's OS, once started
  from that context, interprets it is **unverified** (inference,
  `SKEPTIC_REVIEW_ISOLATION.md` §3 caveat). Canon's normal boot path does not
  program flash, so the risk is assessed as low, but it is not demonstrated.

### 7.2 Bootflag write interrupted — known-dangerous, unrecoverable by traced means

- `EnableBootDisk`/`DisableBootDisk` erase a whole flash block and program it
  back (`[RE]`). Power loss between erase and end of programming loses the block.
- Erased flash reads `0xFFFFFFFF`, which is the "enabled" value, so an
  interrupted *disable* fails **open** (autoload stays on).
- No traced Canon update step restores the block (`CF_STARTUP_LOADING.md` §2.4).
- Whether the block also holds board-adjustment data / ROM-manager regions is
  unknown (block size is run-time).
- **This window has never been tested on any body in this project.** It is the
  reason the bootflag is behind M4.

### 7.3 Official Canon FIR update interrupted — unknown, high severity

- *Corrected 2026-12-01* (`FIRMWARE_RECOVERY_ASSESSMENT.md` §2, §4): 1.0.6 erases
  the main firmware (`0xF8010000`+), the bind resource (`0xF85F0000`+) and the
  marker/bootflag block. It does **not** erase the bootloader (no type-5 item), so
  an interrupted 1.0.6 update leaves the bootloader intact. The marker
  `0xF8000000` stays `0xFFFFFFFF` until every item has been written.
- Whether the bootloader then loads a FIR from the card (marker check, image check
  or forced mode) is **unknown**: the bootloader is not in our images, and 1.0.6
  does not carry one. The flasher also waits, with no timeout, for the MPU's
  acknowledgement before it writes. This project has no tool to reprogram a dead
  bootloader.
- Canon's update UI warns against interruption (general knowledge; not quoted
  from a manual in this repo — labelled (inference) for the warning text).
- **Never tested on this body.** This is the single highest-severity unknown in
  the recovery space.

### 7.4 MPU session interrupted — inferred, not observed

- The MPU supervises the update session; its firmware is **not** in the 30D FIR
  and its behaviour is inferred from ICU code and the hardware record only.
- An experiment that sends intercom messages outside Canon's sequence could
  program the MPU/LPU ROM (`0xC6`) or EEPROM (`0xCB`) — persistent state no tool
  here can restore (R-20). This is why rule M exists and why no MPU probe is
  proposed.

---

## 8. Prioritized unresolved questions

Priority: **P1** = blocks a safety decision or a milestone; **P2** = blocks a
feature/recovery claim; **P3** = improves confidence but not blocking.

| # | Priority | Question | Why it matters | Evidence gap | Source / risk |
|---|---|---|---|---|---|
| Q1 | P1 | What is the bootflag's erase-block size, and does it share `0xF8002000` (board adjustment) or `0xF8004000`/`0xF8008000` (ROM-manager regions)? | Bounds the blast radius of an interrupted flag write; decides whether a flag write can destroy calibration data. | *Answered 2026-12-01 `[RE]`:* 8 KB sector `0xF8000000–0xF8001FFF`. Board adjustment and the ROM-manager stores are in other sectors (static table; Canon's code model of the part). | R-18, `RECOVERY_ARCHITECTURE.md` R9 |
| Q2 | P1 | Does CF card removal actually recover a 30D that is stuck? | Determines whether the standard ML "remove card" step can be given to an operator. | Never tested on 30D; assumed from siblings. | SKEPTIC_REVIEW_ISOLATION §7 |
| Q3 | P1 | Is an interrupted official Canon FIR update recoverable on the 30D? | Highest-severity brick scenario. | *Narrowed 2026-12-01:* bootloader integrity is guaranteed for 1.0.6 (no type-5 item). Open: does the bootloader act on the armed marker (B-R1), and does the MPU acknowledge (B-R2)? | `FIRMWARE_RECOVERY_ASSESSMENT.md` §6 |
| Q4 | P1 | Does the power switch end a hosted SL session without a battery pull? | Decides whether Route A ever needs a battery pull in normal use. | Predicted by P6/P9; not recorded on hardware. | VOLATILE_COEXISTENCE §8 |
| Q5 | P2 | Does `DisableBootDisk` actually disable autoload on the 30D? | Required for the toggle-back path (R-01). | Routine traced; effect on boot unverified. | CF_STARTUP_LOADING §4 |
| Q6 | P2 | Do the 30D bootloader entry addresses match the sibling values (`0xFFFF8AE0`, `0xFFFF89F0`)? | Needed to verify bootflag loading and any bootflag recovery test. | Bootloader not in images. | B2, CF_STARTUP_LOADING §5 |
| Q7 | P2 | Does the bootloader set an "update in progress" flag, and how is it cleared? | Affects whether a volatile run that jumps into Canon's boot leaves a side-effect. | Unverified caveat. | SKEPTIC_REVIEW_ISOLATION §3 |
| Q8 | P2 | Do resource/patch/MPU/EEPROM writes during an official update touch `0xF8000000–0xF800FFFF`? | Closes the "does re-flashing clear the flag?" question. | *Partly answered 2026-12-01:* 1.0.6 has no patch/MPU/EEPROM item; the marker writes rewrite the block but keep the flag. Open: the `WriteResource` target (B-R6). | `FIRMWARE_RECOVERY_ASSESSMENT.md` §2, §4 |
| Q9 | P2 | Does the identity fingerprint discriminate 1.0.4/1.0.5 from 1.0.6? | A wrong-firmware run must fail safe; recovery from a misidentified body depends on it. | **Answered 2026-12-01:** yes, the four words differ and the 1.0.6 gate rejects 1.0.4/1.0.5 (`docs/30D_STARTUP_RECOVERY_EVIDENCE.md` §2.1). Still not checked against a full ROM dump. | R-02, M0 |
| Q10 | P3 | How does the MPU behave during the update session (resume message)? | Would unlock concurrent coexistence — but it is a persistent-write risk. | MPU firmware not available; inferred only. | R-20, VOLATILE_COEXISTENCE §6 |
| Q11 | P3 | Is the bootloader's card-bootability check present on the 30D at all? | Determines whether Route B (bootflag + AUTOEXEC.BIN) is even possible. | No AUTOEXEC/BOOTDISK/EOS_DEVELOP string in main firmware/flasher; bootloader uninspectable. | CF_STARTUP_LOADING §2.1, B2 |
| Q12 | P3 | Can the first 64 KB of flash and the bootloader be dumped read-only from the flasher context? | Closes Q1, Q6, Q8 without a flag write; prerequisite for any M4 work. | Design exists (`CF_STARTUP_LOADING.md` §7); not implemented; needs M1 review. | §7 next steps |

**Recommended order of attack (staying within the "no persistent write" constraint):**
Q12 (read-only dump) → Q1, Q6, Q8 (all answered by the dump) → Q4 (hardware
observation, no write) → Q2 (hardware observation, no write) → Q5 (only after
Q1 is closed and M4 authorized) → Q3 (requires a deliberate, supervised test
that this project is not authorized to run without M4 and a Skeptic pass) →
Q10 (explicitly not pursued; blocked by design).

---

## 9. Confirmed facts vs. inference

| Statement | Status | Source |
|---|---|---|
| Battery removal restores normal 1.0.6 boot after a volatile run | Confirmed `[EXEC]` | `VERIFICATION.md` |
| Official Canon 1.0.6 FIR re-flash restores normal operation | Confirmed `[EXEC]` | `VERIFICATION.md` |
| Route A writes nothing persistent | Confirmed `[RE]`/`[HOST]` | store audit, `transition_audit.py` |
| Canon's flasher error path has no flash write | Confirmed `[RE]` | `CFW_DISPLAY_POC.md` §1 |
| Canon's 1.0.6 FIR erases main fw `0xF8010000`+ and bind resource `0xF85F0000`+, not the bootloader (no type-5 item) | Confirmed `[RE]` (corrected 2026-12-01) | `recovery_check.py` R3–R5, R8 |
| Every official update rewrites the marker/bootflag block twice (flag preserved) | Confirmed `[RE]` (corrects "does not cover `0xF8000000–0xF800FFFF`") | `recovery_check.py` R1, R2 |
| Bootloader re-enters update mode on an armed marker | **Inference** (marker design; Magic Lantern names the word `MAIN_FIRMWARE` on DIGIC IV/V, sibling only; reader not in any 30D package) | `RECOVERY_ARCHITECTURE.md` §4 |
| Canon's flasher verifies the main image before declaring success | **False** `[RE]`: erase/program status ignored, no read-back (R-99) | `recovery_check.py` R13 |
| Recovery after a cleanly written but unbootable main image | **No mechanism**; not establishable from available artifacts | `RECOVERY_ARCHITECTURE.md` §1, FM9–FM11 |
| `EnableBootDisk`/`DisableBootDisk` shape (copy/erase/program block) | Confirmed `[RE]` | `cf_startup_check.py` F2 |
| Erased flash reads `0xFFFFFFFF` = enabled | Confirmed `[RE]` | `CF_STARTUP_LOADING.md` §2.2, §3 |
| No card-autoload route in main firmware/flasher | Confirmed `[RE]` (scoped) | `cf_startup_check.py` F1, F5 |
| MPU supervises the update session; session ends only by power-off | Confirmed `[RE]`+`[EMU]` | P1–P9, `transition_audit.py` |
| Intercom programs MPU/LPU ROM (`0xC6`) and EEPROM (`0xCB`) | Confirmed `[RE]` | P10 |
| Warm restarts failed; cause = open session | Confirmed `[RE]`+`[EMU]` | `VOLATILE_COEXISTENCE.md` §3 |
| Bootflag block size and shared contents | Confirmed `[RE]` 2026-12-01: 8 KB, flags only (static table) | `recovery_check.py` R9 |
| Flag alone in an 8 KB block | Confirmed `[RE]` 2026-12-01 (sector 0 holds marker + bootflag) | `recovery_check.py` R9 |
| CF card removal recovers on 30D | **Inference** (siblings only) | `SKEPTIC_REVIEW_ISOLATION.md` |
| Bootloader entry addresses `0xFFFF8AE0`/`0xFFFF89F0` | **Inference** (sibling values) | `CF_STARTUP_LOADING.md` §5 B2 |
| Bootloader sets "update in progress" flag | **Inference** (unverified caveat) | `SKEPTIC_REVIEW_ISOLATION.md` §3 |
| Official update interruption is recoverable | **Unknown** (never tested) | §7.3 |
| `DisableBootDisk` disables autoload on 30D | **Unverified** (routine exists, effect not shown) | `CF_STARTUP_LOADING.md` §4 |
| MPU-side session behaviour | **Inferred, not observed** | `VOLATILE_COEXISTENCE.md` §2, §6 |
| Power switch exits a hosted session without battery pull | **Predicted, not recorded** | `VOLATILE_COEXISTENCE.md` §8 |

---

## 10. What is explicitly NOT authorized (M4 gate)

The following are **not** authorized by this document and require a separate,
explicit go-ahead, a Skeptic pass, and the prerequisites listed:

- Writing the BOOTDISK flag (`EnableBootDisk`) or clearing it
  (`DisableBootDisk`). Prerequisites: closed Q1, read-only dump (Q12), AC adapter
  or full battery, Skeptic pass, M4 authorization.
- Any firmware flash, including cross-model. Silver Lantern never cross-flashes
  and never writes the main-firmware region (`0xF8010000`+).
- Any MPU experiment (sending intercom messages outside Canon's sequence).
  Persistent-write risk to MPU/LPU ROM and EEPROM (R-20).
- Any test that deliberately interrupts an official Canon FIR update. Brick risk
  with no repair tool (§7.3).
- Bootflag-based autoload (`AUTOEXEC.BIN`) until R-5 and M4 close.

Until those close, **Route A (volatile FIR, nothing persistent) remains the only
authorized execution path**, and battery removal + remove card + power on (with
official FIR re-flash as fallback) remains the only 30D-confirmed recovery.

---

## 11. References (project files)

- `RESEARCH.md` — prior art, loader feasibility, Live View.
- `HARDWARE_MAP.md` — addresses, FIR container, boot path, bootflag routines.
- `RISK_REGISTER.md` — R-01, R-14, R-18, R-20, R-21.
- `ROADMAP.md` — R.3 (recovery docs done), R.4 (warm restart, failed), R.5
  (bootflag recovery, blocked), R.6 (cache-hook recovery, pending).
- `VERIFICATION.md` — evidence ledger and Skeptic reviews.
- `docs/CF_STARTUP_LOADING.md` — bootflag mechanism, power-loss table, fallback.
- `docs/VOLATILE_COEXISTENCE.md` — firmware-update session, failed transitions.
- `docs/PHYSICAL_VALIDATION.md` — SL-VAL-1 procedure and recovery.
- `docs/PHYSICAL_TEST_ISOLATION.md`, `PHYSICAL_TEST_RESIDENT.md`,
  `PHYSICAL_TEST_DRAW0.md` — candidate recovery notes.
- `docs/SKEPTIC_REVIEW_ISOLATION.md` — recovery mechanisms 30D status.
- `docs/RUNTIME_FAILURE_DIAGNOSIS.md` — failed warm restarts.
- `docs/CACHE_HOOK_DESIGN.md` — bootflag integration (M4 gate).
- `FIR_MANIFEST.md` — artifact hashes and recovery copies.
- `tools/cf_startup_check.py`, `tools/transition_audit.py` — reproducible checks.

---

*Produced 2026-11-30 by offline review of the repository. No firmware, card, or
camera was modified. No subagent was used.*