# Desktop recipe library, LUT library and persistent batch development

Status: `[SRC]` `[HOST]`. Host-side desktop workflow only; this is not camera
payload evidence and makes no `[PHOTO]` claim.

Branch: `photo/desktop-library-batch` (implementation commit `7fe3c32`), based on `e25c033`. The native bridge
(`desktop/native`), the frozen `engine/` sources, the `.film` profiles and the
SLN container format are unchanged.

## What was added

The original desktop could develop one sequence and save one file at a time.
This change adds the workflow around that engine:

- an organised recipe library (engine profiles plus user recipes) with
  portable JSON import/export;
- a managed LUT library that validates and copies `.cube` / `.sl3d` files and
  identifies them by SHA-256;
- a persistent development queue with one snapshot per job (recipe, fusion,
  format, output folder, naming pattern, calibration arguments and exact bridge
  command);
- batch planning from the current session: the whole sequence, each frame, or
  groups of up to 64 exposures;
- per-job progress and an overall queue progress bar, cancellation, retry,
  interruption recovery and journal-based resume;
- deterministic output naming with tokens, collision-safe names and an
  explicit overwrite option;
- plain-language error summaries and hints with the full bridge log available
  in the queue's details window.

## Recipes

A recipe is a JSON document:

```json
{
  "schema": "silver-lantern/recipe",
  "version": 1,
  "name": "Portra morning",
  "description": "Warm morning roll with a gentle film curve",
  "tags": ["morning", "portrait"],
  "created_at": "...",
  "modified_at": "...",
  "settings": { "profile": "portra400.film", "mode": "sequence", "...": "..." },
  "lut": { "name": "Safelight identity", "filename": "Safelight-identity.cube",
           "sha256": "...", "size": 154, "title": "Safelight identity" }
}
```

- Built-in engine profiles appear as read-only recipes. They are generated
  from `engine/profiles/*.film`, not duplicated as files.
- User recipes live in `%LOCALAPPDATA%\SilverLanternDarkroom\library\recipes`
  on Windows, or `$XDG_STATE_HOME/silver-lantern/darkroom/library/recipes` on
  Linux. Each save is a temporary file plus atomic replace.
- A recipe records the look, sequence choices and output choices. The sensor
  calibration profile is deliberately not part of the look: applying a recipe
  preserves the session's current calibration.
- Export writes the same portable schema. Import validates the schema and
  version, assigns a unique name when one already exists, and reports a missing
  LUT rather than silently substituting another file.
- A recipe's LUT is a reference, not an embedded binary. Import the LUT into
  the library to complete a recipe that arrived from another machine.

## LUT library

- `.cube` validation requires `LUT_3D_SIZE` between 2 and 65 and enough data
  lines for that lattice. Declared input/output colour spaces remain the
  engine's responsibility; the library does not rewrite a LUT.
- `.sl3d` validation checks the `SL3D` magic, the 2..65 header and the exact
  `8 + n³ × 3` byte size.
- The file is copied into the managed library only after validation. Files
  are de-duplicated by SHA-256. Removing a managed copy never deletes the
  original file the user picked.
- The Film tab's "Choose…" action and the Library window both import through
  this path, so a LUT selected for a recipe is already managed.

## Batch development

### Planning

`desktop/darkroom/batch.py` plans jobs with `develop.py`; every job is fully
validated and its bridge arguments are built before any job is added. A bad
format/fusion combination therefore cannot leave half a batch in the queue.

- Whole sequence: one job with all accepted exposures (1..64).
- Each frame: one single-exposure job per accepted exposure.
- Groups: sequential chunks of 1..64. The camera's eight-exposure policy is
  not used anywhere in this path; `DESKTOP_MAX_EXPOSURES`/the bridge's
  `SL_DESKTOP_MAX_EXPOSURES` remains 64.
- SLN sessions plan entry-number jobs against the one container. The container
  is opened read-only and is never rewritten.
- High-precision formats (16-bit TIFF / linear DNG) keep the existing engine
  restrictions: CR2 only, blend only. A LUT is refused for linear DNG.
- Batch jobs develop images. SLN export remains a single-session action.

### Per-job snapshot

Each queue entry stores:

- its own `FilmSettings` snapshot, recipe name, format and fusion;
- source paths/entries, fingerprints and EXIF needed for naming;
- output folder, naming pattern and resolved output path;
- profile path, calibration bridge arguments, stable grain seed and reference;
- a dedicated `jobs/batch-<id>` work root;
- the exact argument list and cleanup paths.

Changing the current session after queueing therefore cannot change an
already queued job. Retry uses the same arguments, including the same work
root and output path, which is what lets the native journal resume.

### Persistence and interruption

`%LOCALAPPDATA%\SilverLanternDarkroom\batch\queue.json` (Linux:
`.../darkroom/batch/queue.json`) is one atomically replaced JSON document.
Statuses are `queued`, `running`, `done`, `failed`, `cancelled` and
`interrupted`.

- On launch, a job written as `running` becomes `interrupted`; the queue is
  shown but is not started automatically.
- `Resume queue` submits queued and interrupted jobs. `Retry` requeues a
  failed/cancelled job; retrying a completed job creates a new entry with a
  fresh output name. Adding a new batch starts only the newly added entries;
  restored interrupted work waits for an explicit Resume.
- Closing the application marks an in-flight job interrupted unless its final
  output already exists, in which case it is marked done.
- A corrupt queue document is preserved as `queue.corrupt-<timestamp>.json`
  and the application starts with an empty queue rather than overwriting it.
- Cancellation terminates the bridge process, removes the `.part` output and
  keeps the native job folder. Registered fusion (denoise/super-resolution)
  therefore resumes from its verified bands. Unregistered blending restarts,
  which is stated in the UI.

### Output naming

The pattern is a file-name stem, never a path. Tokens:

| Token | Value |
|---|---|
| `{name}` | first source file stem |
| `{sequence}` | session name |
| `{recipe}` | recipe display name |
| `{profile}` | engine profile stem |
| `{format}` | `jpg`, `tif` or `dng` |
| `{date}` / `{time}` | capture date/time, or now |
| `{index}` / `{total}` | zero-padded job number / batch size |
| `{frames}` | exposure count |
| `{fusion}` | blend, denoise or superres |
| `{camera}` / `{iso}` | first exposure metadata |

Illegal characters are replaced, Windows reserved names are avoided, path
separators are refused, and names are made unique against existing files and
already queued jobs (`-2`, `-3`, …). The overwrite checkbox is explicit; only
then may the bridge replace an existing file.

### Error reporting

The bridge's `ERR` line is retained verbatim. `errors.py` adds a short summary
and an actionable hint for known conditions: checksum damage, busy work
directory, unreadable journal, interruption during fusion, output aliasing,
count limits, write/permission errors, memory budgets, profile/LUT problems,
missing sources and RAW decode failures. Queue details show the snapshot, the
full error, the hint, the bridge log tail and the result.

## Files and architecture

```
desktop/darkroom/
  library.py     recipe schema/store, managed LUT library, import/export
  naming.py      tokens, sanitisation, collision handling
  develop.py     shared validation and bridge argument construction
  batch.py       persistent queue, interruption recovery, runner
  errors.py      bridge error classification and hints
  ui_library.py  Library window (recipes + LUTs)
  ui_batch.py    development queue dock and job details
  theme.py       programmatic darkroom palette, styles, aperture mark
  ui.py          window composition and library/queue actions
```

No third-party Python package was added. The TkDND vendor directory is
unchanged. The UI identity uses only Tk widgets and the existing Silver Lantern
branding PNG for the window icon; screenshots use a programmatically generated
test chart, not a user photograph.

## Non-destructive guarantees

- CR2 and SLN sources are opened read-only; the bridge refuses an output that
  aliases a source.
- Rejections, current settings and the selected frame remain in the versioned
  session sidecar.
- Recipes, managed LUT copies, queue JSON and outputs live under the user data
  directory or a folder the user chooses. Batch output defaults to
  `.../exports`, not beside the negatives.
- Tests hash the original CR2 and the SLN container before and after real
  development.

## Verification

See the "Desktop library and batch queue" section in `VERIFICATION.md`.
Summary on Windows (Python 3.12.10, MSVC bridge):

- 104 desktop tests, 9 skipped, all pass with `SL_TEST_CR2` set.
- Real batch: two genuine CR2 inputs produced a 3504x2334 JPEG; original
  SHA-256 unchanged.
- Real SLN: two entries developed; container SHA-256 unchanged.
- Real registered interruption: cancelled at denoise band 9/37, no output or
  `.part` left, retry resumed 9 bands and completed; original unchanged.
- 64 exposures accepted, 65 refused; no 8-exposure cap in the desktop path.

Run from the repository root:

```bash
python -m unittest discover -s desktop/tests -v
```

With a fixture:

```bash
SL_TEST_CR2=/path/to/IMG_8676.CR2 python -m unittest discover -s desktop/tests -v
```

## Screenshots

`docs/screenshots/desktop-library-batch/` contains:

- `01-library.png` — recipe and LUT library window;
- `02-queue-running.png` — queue with per-job progress, recipe snapshots and
  unique output names;
- `03-queue-complete.png` — completed queue.

The demo workspace uses a synthetic grey-step/colour-patch chart and a
generated identity LUT. No user photograph is reproduced. The screenshots are
presentation evidence only; behavioural evidence is the test suite and the
real-fixture results above.
