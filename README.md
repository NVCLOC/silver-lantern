<img src="assets/icon.svg" width="64" height="64" alt="">

# Silver Lantern

A focused DIGIC II / VxWorks firmware extension that turns the **Canon EOS 30D** into a
dedicated digital-film camera: in-camera film simulations, full-resolution multiple
exposure, extended-ISO low-light development, and — where the hardware allows — genuine
sensor Live View with real-time film and multiple-exposure previews.

Not a full Magic Lantern port. It reuses the existing DIGIC II/VxWorks runtime work
(ML 5Dc port, 40D `cache_hack` boot, 400plus, 350D boot tooling) and adds a focused
computational-photography layer on top. GPLv2.

## Status — honest summary

Phase 0/1 feasibility is **established from firmware evidence**; **nothing has executed on a
real 30D yet.** The portable image engine is finished and host-tested; the camera runtime
is drafted but unproven. Full detail in **[PROJECT_STATE.md](PROJECT_STATE.md)**.

| What | State |
|---|---|
| 30D 1.0.6 firmware decrypted, dissected, mapped (206 event procs) | done `[RE]` |
| Loader path identified (40D cache_hack / 5Dc template; bootflag levers found in ROM) | done `[RE]`, not executed |
| **Live View:** genuine sensor LV engine present in 30D ROM; Canon only ever shipped it as a 5×/10× cropped 30 s focus aid | answered `[RE]`/`[DOC]` — full-field preview unproven |
| Film engine (13 profiles) + multiple-exposure + low-light denoise, portable C | done `[HOST]`, 38/38 tests, ARM-cross OK |
| Diagnostic payload (reversible, LED-only, anti-brick gate) | drafted `[SRC]`, compiles for ARM, **not run** |
| Code executing on a real 30D | **none** |

See the sample output: **[docs/FILM_ENGINE.md](docs/FILM_ENGINE.md)**.

## Repo

```
PROJECT_STATE.md HARDWARE_MAP.md RESEARCH.md ROADMAP.md
VERIFICATION.md  RISK_REGISTER.md AGENTS.md  THIRD_PARTY_LICENSES.md
engine/     portable C image engine (host-tested, cross-compiles for ARM) + 13 profiles
payload/    camera-side bring-up diagnostic (reversible, not yet run on hardware)
tools/      FIR decrypt/dissect + firmware xref analysis (Python)
firmware/   derived address maps (no Canon firmware bytes committed)
docs/        film-engine samples + the physical-camera validation procedure
```

## Build & test the engine

```
cd engine && make test        # 38 assert-based checks
make cross                    # compile every engine source for ARM (armv5te soft-float)
./sl film profiles/velvia50.film in.ppm out.ppm
./sl expo add out.ppm a.ppm b.ppm        # linear-light multiple exposure
```

## Verification discipline

Every claim carries a tag: `[RE]` firmware-derived · `[DOC]` vendor docs · `[SRC]` compiles ·
`[HOST]` host test · `[EMU]` emulator · `[EXEC]` ran on a 30D · `[FEAT]` feature works on a
30D · `[PHOTO]` image quality validated. Host/emulator success is **never** treated as proof
of camera behaviour. There are currently **no** `[EXEC]`/`[FEAT]`/`[PHOTO]` claims.

## Safety

No procedure here writes the bootflag, NVRAM, or firmware flash. The first hardware step
(`docs/PHYSICAL_VALIDATION.md`) is reversible and LED-only, refuses to run on anything but a
30D on firmware 1.0.6, and needs the operator's supervised camera and explicit go-ahead.
Silver Lantern never cross-flashes another model.

Created in [T3 Code](https://t3.codes).
