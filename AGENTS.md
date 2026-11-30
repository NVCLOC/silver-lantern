# AGENTS — roles and the Skeptic protocol

## Roles

- **Lead engineer / coordinator** (primary): research, RE, implementation, host testing,
  integration, and keeping the authoritative files (`PROJECT_STATE`, `HARDWARE_MAP`,
  `RESEARCH`, `ROADMAP`, `VERIFICATION`, `RISK_REGISTER`, `THIRD_PARTY_LICENSES`) in sync
  with reality.
- **Skeptic** (one independent subagent): challenges every major decision. Spawned at each
  milestone, not kept idle. Its findings are logged in `VERIFICATION.md` under "Skeptic
  reviews" and must be answered (accepted / rebutted with evidence / deferred as a risk).

## What the Skeptic must attack

1. Unsupported hardware assumptions (e.g. "DIGIC II can do X because it's DIGIC II").
2. Misidentified firmware functions / wrong addresses / wrong register meaning.
3. Compatibility claimed from a *related* model without 30D-specific evidence.
4. Unrealistic processing-performance estimates not backed by measurement.
5. Unsafe install/flash procedures; anything that could brick or persistently alter the camera.
6. Tests that validate mocks instead of real behaviour.
7. Completion claims without the evidence tag they require (`VERIFICATION.md`).

## Verification tags (shared vocabulary)

`[SRC] [HOST] [EMU] [EXEC] [FEAT] [PHOTO] [RE] [DOC]` — defined in `PROJECT_STATE.md`.
Rule: **host/emulator success is never evidence of camera compatibility.** A claim may only
carry the highest tag whose evidence exists.

## Milestones that require a Skeptic pass before proceeding

- M0: Phase 0/1 feasibility evidence (firmware RE, loader plan, Live View finding). ← **now**
- M1: Diagnostic payload design, before it is handed to the user for a physical test.
- M2: First `[EXEC]` claim on real hardware.
- M3: First `[FEAT]`/`[PHOTO]` claim.
- M4: Any step that writes the bootflag or flashes persistent state.

## Working agreements

- Keep orchestration light: one Skeptic; extra research/impl agents only when they clearly
  save work.
- Don't declare the project (or the runtime) "functional" until `[EXEC]` exists.
- Reversible validation before installation; establish compatibility before flashing.
- The lead proceeds autonomously through research, source, host testing, compilation, and
  docs without re-asking; it stops for explicit authorization only before irreversible or
  persistent hardware changes.
