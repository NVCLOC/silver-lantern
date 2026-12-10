# Film Integration Plan — preserved unfinished work vs JPEG ownership contract

## Scope

Review target: preserved unfinished film implementation under
`docs/integration_provenance/unfinished_film_integration/` on
`photography/integration` at `be9d71f` (`be9d71f integrate: add config backend...`).
Source material inspected from git object `be9d71f` (files present in tree; the
`photography/integration` worktree path is prunable in this checkout).

Compared against:

- `photography/engine` @ `2584bcf` — current engine baseline.
- `photography/jpeg-reliability` @ `c97dbe2` (`jpeg: harden output reliability and buffer ownership`) — defines the **new JPEG ownership contract**.

This is a documentation-only review. No engine/source integration was performed.

## New JPEG ownership contract (authoritative: `c97dbe2`)

`engine/src/jpeg.h` on `c97dbe2` establishes:

- **Canonical API only**: `sl_jpeg_begin`, `sl_jpeg_rows`, `sl_jpeg_row`,
  `sl_jpeg_end`, `sl_jpeg_write`, `sl_jpeg_peak_memory`, `sl_jpeg_data`,
  `sl_jpeg_free`, plus `sl_raw_develop_to_jpeg`. Compatibility aliases removed.
- **Ownership/lifetime**: `sl_jpeg_begin` allocates; caller owns until
  `sl_jpeg_free`. `sl_jpeg_end` finalizes (pads/EOI/flush/close-file) and
  reports success/failure but **does not free**. `sl_jpeg_free` releases all
  resources; safe on NULL; exactly once per encoder.
- **Memory buffer**: for `path==NULL`, `sl_jpeg_data()` is valid only after
  `sl_jpeg_end()`, returns finalized bytes owned by encoder until `sl_jpeg_free()`.
  Before end, returns NULL/size 0.
- **Error reporting**: begin returns NULL on invalid args/alloc/open failure; end
  returns 1 only on complete image + all buffered write/flush/close success; write
  returns 1 on complete success. Feed becomes no-op after input/write error or
  after finalized.
- **Validation**: rejects invalid args, incomplete frames, bad strides safely.

Any film integration must preserve this contract. The JPEG encoder remains a dumb
bounded sink; it must not own film/profile policy or grow alias surface.

## File-level assessment

| Preserved file (`be9d71f:docs/integration_provenance/unfinished_film_integration/...`) | Verdict | Rationale | Integration action |
|---|---|---|---|
| `src/jpeg.h` | **Incompatible** | Reintroduces removed aliases; adds many `sl_raw_develop_to_jpeg_*` film/profile variants; includes `film.h` and `profile_io.h` in public JPEG header (layering violation). Contradicts canonical-API and ownership contract. | Do **not** merge. If a raw->JPEG film helper is needed, define a minimal canonical API in the appropriate layer (prefer raw_dev/film integration layer, not jpeg.h) that composes existing canonical JPEG calls and respects finalize/free/data rules. |
| `src/jpeg.c` | **Incompatible / do not integrate wholesale** | Forked from pre-contract encoder: `jpeg_end_common` frees encoder+buffers (violates finalize-only); no `finalized` guard/no-op-after-error behavior as specified; no fwrite/ferror/fflush/fclose failure detection; `sl_jpeg_data` valid-before-end semantics unclear/unsafe; retains alias wrappers. Adds film application inside encoder via `jpeg_dev_row_cb` that casts away `const` from raw_dev RGB row and mutates caller buffer in place before `sl_jpeg_rows` — violates raw_dev callback contract and can corrupt caller data. Also duplicates large encoder implementation, creating merge/regression risk against `c97dbe2` hardening. | Do **not** merge. Extract only the *concept*: apply compiled film per output row in a composition adapter above the JPEG encoder. Reimplement on top of `photography/jpeg-reliability` canonical `jpeg.c`/`jpeg.h`; keep encoder unchanged except narrowly justified hooks. The row callback must not mutate const input; use a scratch row buffer owned by the adapter. |
| `src/film.c` | **Needs review / conditionally necessary** | Adds `black_level` subtraction at start of `sl_film_pixel` (`sl_lin16_to_fx(p->black_level, 65535)`, clamp-subtract in linear). `photography/engine` current `film.c` has no black-level handling. This may be correct only if film profile black level is a film-stage responsibility and not already applied by raw_dev/metadata pipeline; otherwise it risks double subtraction. | Do not integrate blindly. First identify single owner of black-level subtraction across raw_dev -> film -> output. Add/confirm invariant test before adopting. If adopted, document units/range (uint16 over 65535 in linear) and ensure it is applied exactly once. |
| `src/profile_io.c` | **Redundant / regressive** | Preserved `parse_fx` changes decimal parsing to `scale = FX_ONE/10; scale /= 10` accumulation. This loses precision as integer Q16 scale reaches zero; current `photography/engine` uses `int64_t` fractional accumulation (`((int64_t)frac << FX_SHIFT) / fsc`) which is more precise/stable. The preserved README calls this "parse_fx improvement" but the code is worse than current engine. `black_level` key parsing exists in both. | Do **not** integrate preserved `parse_fx`. Keep current engine parser. Only reconcile `black_level`/field handling if film.c black-level decision requires it; verify with profile round-trip/parse tests. |
| `src/denoise.c` | **Necessary (selective)** | Relative to `photography/engine`, preserved version adds memory-bounded 3-row sliding windows for `sl_denoise_hotpixel` and `sl_denoise_luma` (removes full-image src copy), fixes chroma G inversion formula, and adds `sl_denoise_fpn`, `sl_denoise_banding`, `sl_denoise_sharpen`, `sl_denoise_apply_ex`. Provenance README notes extended denoise symbols were recovered because committed tests reference them; they are build/support relevant and also potentially useful for low-light film integration. | Integrate selectively after diffing against current canonical engine denoise. Keep sliding-window memory improvement and G-formula fix if validated by tests. For fpn/banding/sharpen/apply_ex, confirm intended API/behavior against existing tests and profile fields before making them public contract; add targeted tests. Do not carry unrelated behavior changes without evidence. |
| `src/denoise.h` | **Necessary (paired)** | Declares `sl_denoise_fpn/banding/sharpen/apply_ex`; matches denoise.c additions. | Integrate only with the corresponding vetted denoise.c implementation and tests. |
| `src/grain.c` | **Necessary / correct** | Fixes grain amount intermediate precision: `(int64_t)intensity * wgt * nz / ((int64_t)255 * FX_ONE)` avoids `fx_to_int(fx_mul(...))` truncation. Behavior-preserving in intent, numerically safer. | Integrate. Add/retain a deterministic grain regression test covering midtone/high-intensity cases where truncation would differ. |
| `src/expo.h` | **Redundant (comment-only)** | Comment clarifies that full-resolution compositing requires all input frames unless a streaming reader is used. No API/behavior change. | Optional cleanup; not required for film integration. Can be picked up separately if desired. |
| `cli.c` (claimed by provenance README) | **Missing from preserved set** | `docs/integration_provenance/unfinished_film_integration/cli.c` is not present in `be9d71f` tree; provenance README lists it but ls-tree does not contain it. | Do not plan against phantom file. Locate actual CLI delta (dirty worktree diff or another commit) before any CLI integration decision. |
| `README.md`, `tests/RESULTS.md` | **Not integrate as-is** | Unfinished/status artifacts; claims may be stale relative to current engine and jpeg-reliability contract. | Regenerate after real integration with [HOST] evidence and current test counts. Do not copy results forward. |

## Necessary changes for correct film profile integration

1. **Rebase film-to-JPEG work on `c97dbe2` JPEG contract.** Treat
   `photography/jpeg-reliability` jpeg.c/jpeg.h semantics as non-negotiable:
   finalize-only `sl_jpeg_end`, explicit `sl_jpeg_free`, post-end `sl_jpeg_data`,
   canonical API, strict error propagation.
2. **Put film application above the encoder, not inside it.** Implement a small
   composition adapter (raw_dev row callback or dedicated develop helper) that:
   - receives const RGB rows from raw_dev;
   - copies into an adapter-owned scratch row buffer when film mutation is needed;
   - applies compiled `sl_film_t` per row/pixel;
   - passes scratch buffer to canonical `sl_jpeg_rows`;
   - checks encoder `ok`/return paths and propagates failure;
   - finalizes with `sl_jpeg_end`, always frees with `sl_jpeg_free`.
3. **Keep JPEG public header narrow.** Do not include `film.h`/`profile_io.h`
   from `jpeg.h`. Expose any film-aware develop helper from raw_dev/develop layer
   or a dedicated integration header, with a small canonical signature set.
4. **Resolve black-level ownership before integrating `film.c` change.** Prove
   where black level is subtracted exactly once. Add a regression test that fails
   on double-subtraction and passes on the chosen contract.
5. **Take safe denoise/grain fixes.** Integrate grain precision fix; integrate
   denoise sliding-window + formula fix after validation; gate extended denoise API
   on tests and clear profile semantics.
6. **Regenerate docs/tests evidence.** Any integrated behavior needs host tests
   and updated results; no stale RESULTS.md carryover.

## Redundant / incompatible changes to exclude

- **Exclude preserved `jpeg.c`/`jpeg.h` wholesale.** They regress jpeg-reliability
  hardening and ownership semantics.
- **Exclude alias proliferation and variant explosion.** The preserved header adds
  many `sl_raw_develop_to_jpeg_*` names; this conflicts with the canonical API
  direction and creates maintenance/contract ambiguity.
- **Exclude const-cast/mutating raw_dev callback behavior.** It violates data
  ownership and is unsafe for callers reusing buffers.
- **Exclude preserved `profile_io.c` parse_fx.** It is less precise than current
  engine implementation.
- **Exclude stale README/RESULTS claims.** They are not evidence.

## Suggested integration sequence

1. Land/merge jpeg-reliability contract first (or rebase onto it) so encoder API
   is stable.
2. Add a film-row adapter on canonical JPEG/raw_dev APIs; no jpeg.h layering leak.
3. Decide black-level ownership; integrate `film.c` only with invariant test.
4. Integrate `grain.c` precision fix + tests.
5. Integrate vetted `denoise` memory/formula fixes; separately evaluate extended
   denoise API.
6. Add end-to-end host tests: raw->film->jpeg with canonical ownership (`end` then
   `data` then `free`), error injection, and no-const-mutation callback check.
7. Update PHOTOGRAPHY_STATE/RESULTS with [HOST] evidence only after tests pass.

## Evidence notes

- Preserved artifact inventory: `be9d71f:docs/integration_provenance/README.md`.
- JPEG ownership contract: `photography/jpeg-reliability:c97dbe2` commit message and
  `engine/src/jpeg.h`, `engine/src/jpeg.c`, `581b446:engine/tests/JPEG_STREAM_FINDINGS.md` (removed; resolved findings).
- Diffs inspected: `photography/engine` vs preserved `film.c`, `profile_io.c`,
  `denoise.c`, `denoise.h`, `grain.c`, `expo.h`; preserved `jpeg.c/jpeg.h` inspected
  in full. `cli.c` claimed by provenance README but absent from preserved tree.
