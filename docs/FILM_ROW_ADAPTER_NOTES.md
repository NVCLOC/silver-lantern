# Film Row Adapter — status notes

## Scope

This branch implements a streaming film row adapter on the canonical JPEG API
(`sl_jpeg_begin/rows/end/free`) for the `photo/film-row-adapter` assignment.
It is intentionally scoped to per-pixel film application in the streaming row
path. Spatial grain, halation, bloom, and unrelated denoise improvements are
left for separate assignments.

## Older base-branch dependency

- **Base**: `photography/jpeg-reliability` @ `c97dbe2` (canonical JPEG
  ownership contract, per `FILM_INTEGRATION_PLAN.md` @ `12a29a1`).
- This is an older consolidation base relative to later photography integration
  branches/worktrees (for example `photography/integration-raw-jpeg` @
  `6d1199f`, `photography/integration` @ `be9d71f`, and other in-flight photo
  branches visible in `git worktree list`).
- As a result, this work **depends on older base-branch state** and will require
  consolidation/rebase/cherry-pick reconciliation during integration. No
  integration or rebase was performed in this assignment.

## RGB8 round-trip precision limitation

- The adapter receives raw_dev-emitted sRGB8 RGB rows, converts each pixel to
  linear Q16 (`sl_srgb8_to_linear`), applies `sl_film_pixel` in fixed-point,
  then encodes back to sRGB8 (`sl_linear_to_srgb8`) before `sl_jpeg_rows`.
- Because the row interface is 8-bit sRGB, this introduces **RGB8 round-trip
  quantization** at the adapter boundary. The film math itself is fixed-point
  Q16, but input/output precision is limited by the 8-bit sRGB row format.
- A higher-precision linear row interface or end-to-end linear pipeline would
  reduce this limitation; that is consolidation/integration work and was not
  started here.

## Verification

- [HOST] `make -j4 test` in `engine/`: `tests/run` 112 pass, 0 fail;
  `tests/test_jpeg_stream` 610 pass, 0 fail; `tests/test_film_jpeg` 154 pass,
  0 fail.
- Commit: `e2ba087` on `photo/film-row-adapter` (implementation/tests), plus
  this documentation commit.
- Push verified with native Windows `git.exe` to `origin/photo/film-row-adapter`.
