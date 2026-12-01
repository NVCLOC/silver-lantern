# Volatile coexistence with Canon photography after a manual SL launch (EOS 30D, fw 1.0.6)

Prepared 2026-11-30. Offline only: no camera deployment, no write to the camera, CF card, flash
or NVRAM, no subagents. Tags as in `PROJECT_STATE.md`. Every `[RE]` fact marked P1–P10 is
re-derived from Canon's 1.0.6 images by `tools/transition_audit.py` on each run, with a negative
control per fact (§7).

**Question.** After the user launches Silver Lantern by hand (Firmware update menu → our FIR),
can the camera go back to normal Canon photography with SL still in RAM, without writing
anything persistent? Why did the earlier runtime transitions fail?

## 1. Answer

| Mode | Reachable without a persistent change? | Status |
|---|---|---|
| **Sequential**: an SL session, then normal photography after a power-switch cycle | **Yes.** Canon's flasher stays the session owner; the power switch ends the session through Canon's own exit (MPU `TERMINATE` → `COM_CMD_SHUT_DOWN`); the next power-on is stock 1.0.6 | exit path `[RE]` + `[EMU]` (P5, P6, P9); power-switch exit not yet recorded on hardware |
| **Concurrent**: SL resident while Canon's application shoots | **No known path.** A firmware-update session is supervised by the MPU. Canon's main CPU code enters it with a watchdog reset and leaves it only by an MPU power-off. Every runtime transition we tried re-entered the main firmware inside a session that was still open | blocked (§6) |

The three failed warm restarts (A, A2, S-DRAW0) and the resident cache-hook crash share one
established cause: our code replaced Canon's flasher, which runs the MPU's side of the session,
and then started Canon's main firmware while the session was still open (§3). The earlier
leading hypotheses (pool exhaustion, transcription error, display writes) are not needed to
explain the failures. Display writes were already ruled out by DRAW=0.

The architecture that follows (§5) is **SL as a guest of Canon's update session**. Canon's flasher
keeps the session, SL code only runs in Canon's task contexts, nothing enters the main firmware's
boot path, nothing is stored into flash space, and SL sends no MPU message. All five rules are
checked by `tools/transition_audit.py`. Every hardware result to date agrees with the audit's
verdicts (§4).

## 2. The firmware-update session, from the main CPU's side `[RE]`

Canon's own log strings call the main CPU (DIGIC II) the **ICU** and the power/control
microcontroller the **MPU** (`"[Firmup] COM_CMD_SHUT_DOWN ICU -> MPU"`, flasher `0x8061E8`). They
talk over the "intercom": a packet `[len+2, class, data…]` built by `0xFFB08EF8` (main firmware)
and `0x8B9EB8` (flasher). Incoming classes are routed by `0xFFA6684C` / `0x8B99B8`: `0x01–0x7F`
data and commands, `0x80–0x8F`, `0x90–0x9F`, `0xA0–0xBF` keys, `0xC0–0xEF`, `0xF0–0xFF`.

| # | Step | Evidence |
|---|---|---|
| P1 | Menu "Firmware update" → event proc `StartFirmup` (`0xFF81E144`) → intercom `{0x61, 0}` to the MPU | words at `0xFF81E144..0xFF81E158`, send chain `0xFFA66A18 → 0xFFB08EF8` |
| P2 | The MPU answers `0x61`. The main firmware's command table `0xFF823E98` routes it to `0xFF8244D0`, which runs the power-off settings save `0xFF820AE0` (`MainDriveInfo`, `MainPreserveData`, `MainPUPropData`, then `{0x75, 0}` to the MPU) and tail-calls `SelfReset` | `0xFF8244E4`, `0xFF8244EC → 0xFF94514C → 0xFFB289A0` |
| P3 | `SelfReset` writes the watchdog block `0xC0410000`: the main CPU resets itself | `0xFFB289C0..0xFFB289D0` |
| P4 | The main firmware has no literal in the bootloader region (`0xFFFF0000+`) and no FIR reader (`docs/CF_STARTUP_LOADING.md` §2.1). The FIR is loaded after the reset, by code that is not in our images | literal scan: 0 hits |
| P5 | Canon's flasher, on the error path that every SL build uses, registers the MPU command handler `0x805EBC`, creates its message task, sends `{0x61, 1}` and waits for the MPU's acknowledgement (semaphore `*0x1C2C`) | `0x801324`, `0x8013AC..0x8013C8` |
| P6 | The session exit: MPU `TERMINATE` (`0x5C`, power switch or card door) → handler posts message 5 → message-task case 5 sends `COM_CMD_SHUT_DOWN` (`0x52`) to the MPU, which powers the camera off | `0x805EE0` table, `0x805C14`, `0x806278 = 0x8063CC` |
| P7 | The flasher holds no reference to the main firmware's boot path: Canon never returns from a session to the main firmware | literal scan of the flasher: 0 hits in `0xFF810000..0xFF810C64` |
| P8 | Canon's cold path `0xFF810000 → 0xFF810054 → 0xFF81008C → .data copy → usrInit 0xFF810B6C` has no cache or protection-unit operation. The warm-reset block `0xFF81017C` has no caller | code walk; branch and literal scan |
| P9 | `[EMU]` P6 run on Canon's code: `TERMINATE` into `0x805EBC` posts message 5; the message task's dispatch of it sends class `0x52` with no data | Unicorn, ARM946 model; kernel calls stubbed |
| P10 | The same intercom programs the MPU and LPU ROM (class `0xC6`) and EEPROM (`0xCB`) during an update | `0x80316C`, `0x8031C0`, `0x803214` with the `WriteMpuRom`/`WriteLpuRom`/`WriteEepRom` strings |

Also seen, not in the checker: a valid update additionally sends `{0x61, 2}` before writing
(and sets the flash word `0xF8000000` to `0xFFFFFFFF`, clearing it when done) and `{0x61, 3}`
after (`0x806330..0x8063B4`). The MPU's `SHUT_DOWN` (`0x52`, MPU → ICU) posts message 6, which
tears down the dialogs (`0x805CC8`, `0x8063F0`).

So the update is a **session that the MPU supervises**: the main firmware asks the MPU for it,
resets itself, and the flasher reports its progress to the MPU. In Canon's code the session ends
only with power off. What tells the bootloader to load the FIR instead of the main firmware after
the watchdog reset is not visible to us. The MPU, which was told by `0x61`, is the only party we
found that knows. That last point is an inference.

## 3. The failed runtime transitions: causes

The three warm restarts (`R-14`) were all built from `payload/runtime` (`entry.S`, `boot.c`):
the FIR **replaced Canon's flasher** with our code, which replayed Canon's warm-reset block,
called Canon's cold-boot `.data` copy `0xFF8100BC`, and ran a RAM clone of `usrInit` (pool end
lowered, root routine wrapped).

| Test | Build | Observed (operator) |
|---|---|---|
| A | 64 KB reserve | task ran (3 lamp blinks); LCD black; no shooting, no files; battery pull |
| A2 | 8 KB reserve, card sha256 `68b96eea…` (binary not preserved) | Canon's menu after a delay, frozen; no input, no files; battery pull |
| S-DRAW0 | DRAW=0, `361de548…` | menu after ~2 min, frozen; no error code; battery pull |

**Established cause (C1).** Each transition started Canon's main firmware while the MPU's update
session was still open: the main firmware had sent `{0x61, 0}`, the MPU had acknowledged and the
main CPU had reset itself (P1–P3), and nothing afterwards advanced or closed the session. Our
payload never initialised the intercom, never sent `{0x61, 1}`, and handled no MPU command. Canon's
code defines no way from that state back to normal operation other than power off (P5–P7). The
restarted main firmware therefore ran its normal startup, which exchanges many messages with the
MPU (it sends, for example, `0x1C`, `0x57`, `0x69` and `0x6B`, and handles the MPU's battery type
`0x65` and battery level `0x66` in `0xFF822920`), against an MPU that was not in normal operation. `tools/transition_audit.py` reproduces this for
the preserved binaries: rule S (session owner replaced) and rule H (enters Canon's boot at
`0xFF8100BC`) both fail.

**Established for the replacement payloads, scoped (C2).** A payload that replaces the flasher
has no handler for the MPU's `TERMINATE`, so the power switch cannot end the session. That
explains the battery pull after the diagnostic payload, which never started the main firmware.
In A, A2 and S-DRAW0 the restarted main firmware had its own `0x5C` handler (`0xFF823E98` table →
`0xFF824340`), so why the switch did not power off there is not established.

**Consistent with C1, not proven (needs MPU-side observation):**
- *Frozen input.* In the flasher session, the MPU delivered only Quick Control Dial and SET key
  messages. The Main Dial and MENU produced no `0xA0–0xBF` message (`[EXEC]` key log,
  `docs/SL_INPUT.md`). A main firmware running inside the session would see at least that
  restriction.
- *~2 min to the menu, FIO never available.* Startup steps waiting on MPU replies that do not
  come, then timing out.
- *A black, A2 menu.* The reserve size changed the symptom. It is a secondary factor, not the cause.

**Earlier hypotheses** (`docs/RUNTIME_FAILURE_DIAGNOSIS.md` §6): pool exhaustion (1) is
secondary at most. A transcription error (3) is not needed to explain the failures, and none was
found. The sub-MCU state (2) was "unsupported"; it is now the established cause at the protocol
level, though the MPU's internal behaviour is still unobserved. Display writes (9) stay ruled out.

**The resident cache-hook crash** (2026-11-30, `e6a382d8…`: no lamp, no boot, battery pull) went
through the same open session (C1), and had five more defects, all established offline:

| # | Defect | Evidence |
|---|---|---|
| D1 | Stores into flash-mapped ROM addresses `0xFF81018C`, `0xFF810190`, `0xFF811328`, `0xFF81132C`. Unless a cache absorbs them, these are bus writes to the NOR flash | audit rule F, emulated |
| D2 | Enters Canon's cold path with `c1 = 0x1004` (I- and D-cache enable bits set, protection unit off); that path does no CP15 operation before `usrInit` (P8). What this combination does on the ARM946E-S is not established here | audit rule C, emulated |
| D3 | The two NOP fakes target the warm-reset block `0xFF81017C..`, which the cold path never runs (P8) | branch and literal scan |
| D4 | A data-side store cannot change what the instruction side fetches on a Harvard-cache ARM9 without explicit cache maintenance or lockdown, so the hook at `0xFF811328` could not have taken effect | `[DOC]`, general ARM9 cache behaviour; not measured |
| D5 | Linked at `0x800000`, run at `0x800030`: the absolute self-pointers, including the `sl_hook` address it stores, are 0x30 bytes off | `docs/CFW_DISPLAY_POC.md` §6 |

Which defect stopped the camera first cannot be told offline. D1, D2 and D5 can each crash the
camera early. D3 and D4 mean the hook could not have worked even without them.

**The isolation candidate** (`349bb475…`, jump to `0xFF810000`) was never run; the CFW PoC
replaced it on the card. The audit gives it the same S+H verdict as the warm restarts, so running
it would not test anything that C1 leaves open. It should not be run.

## 4. Audit against the hardware record

`tools/transition_audit.py`, run 2026-11-30 on every preserved FIR (verdicts are asserted for
the known hashes):

| FIR | Build | Kind | Rules failed | Hardware outcome |
|---|---|---|---|---|
| `dfb5dc6f` | diagnostic | replacement | S | ran (lamp); battery pull to exit |
| `361de548` | runtime DRAW=0 | replacement | S H (boot at `0xFF8100BC`) | frozen menu after ~2 min; battery pull |
| `e78b5619` | runtime, on the card before DRAW=0 | replacement | S H | not recorded |
| `c84367a3` | runtime DRAW=1 (alt) | replacement | S H | not run |
| `e6a382d8` | resident cache-hook | replacement | S H F C | no lamp, no boot; battery pull |
| `349bb475` | isolation | replacement | S H | not run |
| `92fdf14b` | CFW PoC | hosted (15 words) | – | text shown |
| `f8f7a27b` | SL text | hosted (1 word) | – | text shown |
| `3206788a` | SL input key log | hosted (2 words) | – | keys read; ISR freezes (R-16, a separate cause covered by `tools/sl_input_fir.py`) |
| `84d85890` | SL input task | hosted (2 words) | – | not run |
| `d4c272eb` | SL input task + stack | hosted (2 words) | – | Quick Control Dial and SET work, no freeze reported |

Every build that kept Canon's flasher as the session owner ran as designed, apart from its own
bugs. Every build that replaced the flasher needed a battery pull, and every build that entered
Canon's boot failed to reach normal operation.

## 5. Architecture: SL as a guest of Canon's update session (nonpersistent)

```
 power on (stock 1.0.6) ──► Canon menu: Firmware update ──► {0x61,0}, settings saved, watchdog reset
          ▲                                                   │ (Canon, P1–P3)
          │                                                   ▼
          │                         bootloader loads 30D00107.FIR at 0x800000 (Canon)
          │                                                   ▼
          │            Canon flasher, error path: intercom up, {0x61,1} acked (P5)   ◄─ session owner
          │                 │ draw callback 0x801C60 ──► SL text   (guest, task context)
          │                 │ message-task case 7    ──► SL input  (guest, task context)
          │                 ▼
          └── MPU powers off ◄── COM_CMD_SHUT_DOWN ◄── msg 5 ◄── MPU TERMINATE (power switch) (P6, P9)
```

Rules, each tied to a cause in §3 and checked by `tools/transition_audit.py`:

| Rule | Requirement | Why |
|---|---|---|
| **S** session owner | Canon's flasher code that runs the session (intercom driver `0x8B99B8–0x8B9F44`, error-path handshake `0x801314–0x8013D4`, MPU command handler `0x805EBC`, `TERMINATE`/`SHUT_DOWN` posts `0x805C14–0x805D7C`, message types 0–5 and case 5) is present and byte-identical | C1, C2: the MPU expects this side of the protocol, and it is the only clean exit |
| **H** no handover | Nothing enters Canon's main-firmware boot path (`0xFF810000–0xFF810C64`) | C1: no Canon-defined resume exists (P7) |
| **F** no flash-space stores | No store to `0xF0000000+`; guests hold no literal there | D1; the bootflag and update flags live there |
| **M** no MPU messages | SL code never reaches the intercom send or callback setters (`0x8B9B84–0x8B9F44`) | P10: the same channel writes the MPU ROM and EEPROM |
| **C** caches off at boot entry | If anything ever enters Canon's cold path, I/D cache and protection unit are off | D2, P8. Moot while H holds; kept for any future handover |

What it gives: SL runs in a session the MPU accepts, which is the context of every stable hardware
run so far. It returns to stock photography through Canon's own exit, and it writes nothing
persistent: Canon's error path has no flash write (`docs/CFW_DISPLAY_POC.md` §1). What it does not
give: SL while Canon's application is shooting.

Existing builds already follow it: SL text, SL input and the CFW PoC pass S, H, F and M. No new
payload code is needed for the sequential mode. The remaining gap is a hardware observation (§8).

Memory note, for any future handover: the 512 KB above `sysMemTop` (`0x180000`) is **not** free.
The main firmware's init passes `0x180000`/`0x40000` and `0x1C0000` to `0xFFB1F238` (debug-log
setup, `0xFF811140..0xFF811158`). Canon's heap is `[0x200000, 0x800000)` (`0xFF8112E4`).

## 6. Concurrent coexistence: what it would need

It needs one thing that Canon's ICU code does not contain: **a way for the MPU to leave the update
session and resume normal operation without cutting power to the main CPU and its RAM.** Only with
that would a handover (Canon's cold path with the caches off, a resident region that Canon's boot
leaves alone, a root hook as in `payload/runtime/boot.c`) have a chance. The MPU's firmware is not
in the 30D FIR (the items are listed in `HARDWARE_MAP.md` §2), so its behaviour cannot be read
offline. Finding a resume message would mean sending intercom messages outside Canon's own
sequence to a microcontroller whose ROM and EEPROM are written over that same channel (P10). That
is a persistent-state risk of the same order as the bootflag. It is **not** proposed. It would
need its own design, an M4-level review and explicit authorisation.

The VxWorks-level transition itself (warm-reset block, `.data` copy, `usrInit` clone) was not
shown to be at fault: the emulator follows it to `usrInit`, and on hardware it brought up Canon's
kernel, our task and, in A2, the GUI.

## 7. Verification

```
python3 tools/transition_audit.py <30d00106.fir> <30d00106 decrypted> <MAIN_FIRMWARE.bin> [FIR ...]
```

Through WSL, 2026-11-30, Python 3 with unicorn 2.1.4 and capstone 5.0.7: `RESULT: PASS`.

- **Facts:** P1–P10 ok on Canon's images.
- **Fact controls:** each of 10 single-word mutations of Canon's images makes its fact fail. P6's
  mutation (case 5 sends `0x53`) is also caught by P9, which runs the same code. That overlap is
  declared.
- **Audit controls:** 10 synthetic FIRs, each with the expected verdict. They are Canon's flasher
  with the failing index (passes), a hook word only (passes), a session word changed (S), a guest
  literal `0xFF810000` (H), a guest literal `0xF8000004` (F), a guest `bl` to the intercom send
  (M), `b .` (S), a jump to reset (S H), caches on plus the jump (S H C), and a store to ROM (S F).
- **Historical FIRs:** all 11 match their expected verdicts (§4).

Limits:
- The emulation maps MMIO as plain memory and tracks only CP15 `c1`; other CP15 operations are
  skipped.
- P9 stubs the kernel's allocate, post and log calls. It shows Canon's dispatch logic, not the
  MPU's reaction.
- The guest scans for rules H, F and M are static and conservative: a literal that is never used
  would still fail a build.
- "Hosted" means the same data offset and at most 64 changed flasher words.
- MPU behaviour is inferred from the ICU code and the hardware record only.

## 8. Next steps

1. **Hardware, when testing resumes (not done here):** with any hosted SL FIR, end the session
   with the power switch. Record whether the camera powers off within a few seconds without a
   battery pull, and whether the next power-on shoots normally on 1.0.6. P6/P9 predict yes. This
   is the only hardware observation the sequential mode still needs.
2. Run `tools/transition_audit.py` on every FIR before it goes to the card, next to the
   build-specific verifiers.
3. Do not run the isolation candidate or any other replacement payload that enters Canon's boot:
   the audit already predicts their failure, and each one costs a battery pull.
