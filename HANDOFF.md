# HANDOFF — Desktop darkroom library, batch queue and workflow completeness

Resume point for another model. This file is the authoritative progress record for this
worktree; conversation history is not.

## Objective

Improve Silver Lantern Digital Darkroom's desktop usability and workflow completeness:

- organized recipe and LUT library, with recipe import/export
- batch development with per-job settings
- persistent job queue with progress, cancellation and resumable jobs
- deterministic output naming and clear, actionable error reporting
- coherent digital-darkroom visual identity, no unnecessary third-party dependencies and
  no AI-generated artwork
- originals (CR2) read-only; existing SLN interoperability preserved
- desktop stays at its own 64-exposure limit (the camera's 8-exposure policy is unrelated)
- modular additions; the native photography bridge and frozen engine are not rewritten

## Location and provenance

- Worktree: `C:/Users/Ari/.t3/worktrees/silver-lantern/desktop-library-batch-3388`
- Branch: `photo/desktop-library-batch`
- Base commit: `e25c033` (`docs: correct the Vulkan SR and sensor calibration commit attributions`)
- Created with `git worktree add -b photo/desktop-library-batch <path> e25c033`.
- Main repository is untouched; this worktree has no other worker's uncommitted files.

## Constraints in force

- Follow `AGENTS.md`: WSL Bash for POSIX/Linux commands; native Windows `git.exe` for remote
  operations if WSL auth is unavailable; never force-push; stage only owned paths.
- No changes to `engine/` (frozen alpha), `desktop/native/` (native bridge), `.sln` format,
  release artifacts, firmware, or other workers' files.
- No third-party Python dependencies. Tkinter + stdlib only. Vendored TkDND untouched.
- No AI-generated artwork. The UI uses Tk widgets and the existing Silver Lantern icon.
  Screenshots use a programmatically generated test chart, not a user photograph.
- Do not claim `[PHOTO]`; this is `[SRC]` `[HOST]` desktop work.

## Implementation decisions

1. **Library data model** (`library.py`)
   - Recipe JSON schema `silver-lantern/recipe` v1, versioned and portable.
   - Built-ins are generated from `engine/profiles/*.film`; user recipes are individual
     atomic JSON files under `paths.recipes_dir()`.
   - Recipes store a LUT descriptor (name/filename/SHA-256/size), not a machine path.
     Calibration is session input, not part of the look, so applying a recipe preserves it.
   - LUTs are validated before copying: `.cube` needs `LUT_3D_SIZE` 2..65 with enough data
     lines; `.sl3d` needs magic, 2..65 and exact `8+n³×3` length. Managed copies are
     de-duplicated by SHA-256; removing one never touches the source.
2. **Naming** (`naming.py`)
   - Stem-only patterns, escaped braces, explicit token table, illegal character and
     Windows reserved-name handling, format extension exactly once, and collision-safe
     `-2/-3` names. Overwrite is explicit.
   - Batch planning also receives outputs already taken by queued jobs, so two separate
     queue actions cannot target the same path.
3. **Shared planner** (`develop.py`)
   - One validation/argument path used by batch and tests. Keeps the bridge untouched and
     encodes the desktop 1..64 limit, high-precision restrictions, source aliasing refusal,
     LUT presence, and DNG/LUT refusal.
4. **Persistent queue** (`batch.py`)
   - One atomic `batch/queue.json`; each job stores its complete settings snapshot, source
     descriptors, output path, work root, exact arguments and cleanup paths.
   - On load, `running` becomes `interrupted`; queued/interrupted jobs are only submitted by
     an explicit Resume. A corrupt queue is quarantined, not overwritten.
   - Cancel terminates the process and removes `.part`; the work root remains for the native
     journal. Retry reuses identical arguments and work root, so registered denoise/SR
     resumes. Retrying a done job creates a new queue entry with a fresh output name.
   - Closing the app marks running jobs interrupted unless their output was already committed.
5. **Job manager fix** (`jobs.py`)
   - Cancellation can race `Popen` startup (the UI can press Cancel while the process object
     is still absent). The worker now checks `cancelled` immediately after starting the
     process and terminates it before reading stdout. A bounded bridge log and
     `error_hint` are retained.
6. **Error reporting** (`errors.py`)
   - Raw `ERR` text is retained; stable phrases map to a short summary and an actionable
     hint. Queue Details shows snapshot, output, error, hint, log tail and result.
7. **UI** (`theme.py`, `ui_library.py`, `ui_batch.py`, `ui.py`)
   - Programmatic charcoal/amber identity; aperture mark on a Canvas; existing project icon.
   - Library is a dedicated window (owned by the main window) with recipe search and LUT
     management, because the right sidebar is too short once the queue dock is visible.
   - The queue is a bottom dock with per-job rows, overall progress, resume/cancel/retry/
     remove/details/clear, and a compact add-job strip. Minimize collapses the table and add
     strip. The desktop limit and read-only originals are stated in the dock.
   - Applying a recipe updates the Film controls; the Library action remains available while
     other jobs run.

## Completed changes

- [x] Worktree/branch from `e25c033`; baseline understood (57 tests, one intermittent cancel
      failure reproduced).
- [x] `paths.py`: library, LUT, batch and exports locations.
- [x] `naming.py`, `develop.py`, `errors.py`, `library.py`, `batch.py`.
- [x] `jobs.py` cancellation-race fix, bridge log tail, error hints.
- [x] `theme.py` and the darkroom palette; existing icon.
- [x] `ui_library.py` Library window, recipe apply/save/import/export/delete, LUT
      import/use/remove/clear.
- [x] `ui_batch.py` persistent queue dock, per-job settings snapshots, batch planning,
      progress, cancellation/retry/remove/details, output naming and overwrite control.
- [x] `ui.py` integration, Library button, queue dock, recipe actions, close/interruption
      handling, tracked Tk `after` cleanup.
- [x] Tests: naming, library/LUT, develop validation, queue persistence/interruption/resume,
      startup cancellation race, real CR2/SLN batch and real journal resume, UI workflow.
- [x] Real fixture verification and synthetic screenshots.
- [x] Docs: `desktop/README.md`, `docs/DESKTOP_LIBRARY_BATCH.md`, `VERIFICATION.md`,
      `PROJECT_STATE.md`.
- [x] Final full suite with real fixtures: 103 tests, 9 skipped, 75.030 s, OK; no-fixture
      suite: 103 tests, 21 skipped, 22.237 s, OK.
- [x] Primary implementation commit `7fe3c32` (`desktop: add recipe/LUT library and persistent
      batch queue`) and the follow-up queue-start semantics commit, pushed to
      `origin/photo/desktop-library-batch`. Use `git log e25c033..HEAD` for the exact tip.
- [ ] Optional follow-up: record the final docs commit SHA (the implementation commit is
      already recorded in `VERIFICATION.md`).

## Verification commands and latest results

From the worktree root in PowerShell:

```powershell
$env:SL_DARKROOM_HOME="$env:TEMP\sl-full-home"
$env:SL_DARKROOM_BUILD="$env:TEMP\sl-darkroom-build"
$env:SL_TEST_CR2="C:\Users\Ari\.t3\projects\silver-lantern\artifacts\fixtures\canonraw\IMG_8676.CR2"
$env:SL_TEST_CR2_2="C:\Users\Ari\.t3\projects\silver-lantern\artifacts\fixtures\canonraw\IMG_9013.CR2"
python -m unittest discover -s desktop/tests -v
```

Latest result: **104 tests, 9 skipped, 72.093 s, OK** (Windows, Python 3.12.10, MSVC bridge).
Without `SL_TEST_CR2`, the same suite runs 104 tests with 21 skipped in 20.000 s, OK.
The 37 frozen photography hashes pass. The initial Tk `after`-script noise from destroyed
test roots was fixed by tracking/cancelling callbacks and a `_closing` guard.

Targeted real tests:

```powershell
python -m unittest desktop.tests.test_batch_real -v
```

Latest result: 3 tests OK. Real evidence:

- two genuine CR2 inputs → 3504x2334 JPEG, 482,323 bytes, original SHA-256 unchanged;
- two-entry SLN → developed entries, container SHA-256 unchanged;
- denoise cancelled at progress 0.5546 (`denoise band 9/37`), no output/`.part`, retry
  completed with `bands_resumed: 9`, `bands_rendered: 28`, output 24,535,148 bytes,
  original SHA-256 unchanged.

Screenshots (synthetic demo workspace):

- `docs/screenshots/desktop-library-batch/01-library.png`
- `docs/screenshots/desktop-library-batch/02-queue-running.png`
- `docs/screenshots/desktop-library-batch/03-queue-complete.png`

No user photograph is in the screenshots. They were captured with a PrintWindow-based
script so only the Silver Lantern windows were read; no desktop pixels were captured.

## Known limitations / unresolved work

- Recipe export does not bundle the LUT binary; importing a recipe without the LUT warns
  and applies the look without that LUT. This is deliberate and documented.
- Batch development writes images only; SLN export stays a single-session action.
- A cancelled unregistered blend restarts on retry; only registered fusion resumes bands.
- Queue JSON is version 1; a future schema must add a migration rather than overwrite.
- `git push` is complete. `origin/photo/desktop-library-batch` contains the implementation
  commit `7fe3c32` and the subsequent verification/handoff documentation commits. Verify the
  tip with `git ls-remote origin refs/heads/photo/desktop-library-batch`.
- Optional extra confidence: run the same suite under WSL if WSL tooling is available; the
  Windows/MSVC bridge and real-fixture results above are the recorded evidence.
- The screenshot capture script and demo script live only under `%TEMP%` (not repository
  files); the committed screenshots are the deliverable.

## Immediate next actions

1. The assignment is complete on `photo/desktop-library-batch`; the implementation commit is
   `7fe3c32`, followed by documentation commits on the same branch.
2. If a reviewer requests another frontend/host pass, use the commands above; do not rewrite
   the native bridge or engine to satisfy a UI request.
3. Do not merge or force-push; hand the branch to the integrator.
