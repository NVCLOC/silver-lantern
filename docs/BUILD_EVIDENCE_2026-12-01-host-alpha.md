# Host Alpha Build Evidence (2026-12-01, master)

Independent verification pass on current `master` after the uint16_t RAW sample
migration present in the working tree. This record focuses on verification; it
does not duplicate the reproducible release worker's packaging flow. Final release
packaging should be produced by the existing release worker and must include the
completed host alpha and latest integrated master changes.

## Scope / provenance

- Branch: `master`
- HEAD: `715f5670446296df8c109127745f515abbdbd66c` ("validate: EOS 30D RAW fixtures, 13 profiles, spatial+JPEG [HOST]")
- Verification date: 2026-12-01 (UTC)
- Host: Linux wintop 6.18.58.1-microsoft-standard-WSL2 x86_64 GNU/Linux (WSL)
- Toolchain: `cc`/`gcc` (system), `make`, `python3`, `arm-none-eabi-gcc (15:13.2.rel1-2) 13.2.1 20231009`
- Working tree: dirty with pre-existing unrelated changes; no unrelated files staged/committed by this verification.

## Rebuilds

| Artifact | Command | Result | SHA-256 |
|---|---|---|---|
| Engine host CLI/tools | `make -C engine clean && make -j4` | PASS | `engine/sl` `b2ca0ce0ef68363eaa3f3f81e77dfb82ce5e43c3e4760dfc537d95215bb1d86b`, `engine/slsim` `2841419d45704be677513069398b1bd08c7b1b89c8f916ec4eb0aaf11fe3c994` |
| Host alpha integration app | `make -C host_alpha clean && make -j4` | PASS | `host_alpha/sl_host_alpha` `aa624640ddd8b2a916686fa4ff882033e3633f57553e19ea9a2a5e5dc5aed893` |

## Regression tests (all enabled suites run)

| Suite | Command | Result |
|---|---|---:|
| Engine core tests | `SL_TEST_CR2=../artifacts/fixtures/canonraw/IMG_9955.CR2 SL_TEST_CR2_14BIT=../artifacts/fixtures/canonraw/IMG_9955.CR2 make -C engine test` (runs `tests/run`, `test_jpeg_stream`, `test_film_stream`, `test_film_jpeg`) | `197 + 654 + 317 + 154 = 1322 passed, 0 failed` |
| Engine config tests | `make -C engine config-test` | `110 passed, 0 failed` |
| GUI tests | `make -C gui clean && make -j4 test` | `279 passed, 0 failed` |
| Runtime tests (positive + negative controls + ARM externals) | `bash runtime/test.sh` (historical; removed in 6c6d2a8, now `make -C runtime test`) with temp CRLF-sed workaround (see note) and `SL_TEST_CR2` set | `194 checks, 0 failed`; 18 negative controls rejected; ARM build externals clean |

**Runtime note:** `runtime/test.sh` failed initially with `FAIL control 'no unwind on init failure': sed did not apply` because `runtime/sl_runtime.c` has CRLF line endings in the dirty working tree and the script's `sed` pattern did not match `\r`. Verification reran the script from a temp copy with the mutant application made CRLF-tolerant (`sed ... | tr -d '\r' > $T/m.c`) and with `SL_TEST_CR2` set; the full script then passed. The source file was not modified.

## Genuine RAW decoding (post-uint16_t migration)

Rebuilt `engine/tests/validate_raw` against current engine objects and ran it on
four genuine Canon EOS 30D CR2 fixtures from `artifacts/fixtures/canonraw/`
(private, gitignored; model verified by EXIF/TIFF Model tag before validation).

Command:

```bash
./engine/tests/validate_raw artifacts/validation/verify_2026-12-01 engine/profiles \
  artifacts/fixtures/canonraw/IMG_9955.CR2 \
  artifacts/fixtures/canonraw/IMG_9013.CR2 \
  artifacts/fixtures/canonraw/IMG_8676.CR2 \
  artifacts/fixtures/canonraw/IMG_9963.CR2
```

Result: **all renders returned `rc=0`** for 4 RAWs x 13 profiles x 2 modes (pixel + spatial) plus no-film baselines. No `FAIL`/nonzero rc found in `artifacts/validation/verify_2026-12-01/validation_report.txt`. Spatial film peak memory reported by `sl_film_stream_peak_memory()` ranged 11,292-209,072 bytes depending on profile radii. This is `[HOST]` evidence only; not `[EXEC]`/`[FEAT]`/`[PHOTO]`.

## ARM compilation

| Target | Command | Result |
|---|---|---|
| Engine ARM cross sanity | `make -C engine cross` | PASS; all listed engine sources compiled for `armv5te` soft-float; `scan_jpeg_file stack OK: 592` |
| GUI ARM cross sanity | `make -C gui cross` | PASS; `sl_gui_model.c` and `sl_gui_render.c` compiled for `armv5te` soft-float; stack usage reported, `ARM build OK` |
| Runtime ARM externals | `arm-none-eabi-gcc -march=armv5te -marm -mfloat-abi=soft -std=c99 -Os ... -c sl_runtime.c` | PASS; externals limited to `__aeabi_ldivmod memcpy memset sl_color_init sl_config_defaults sl_config_load_file sl_config_save_file sl_config_select_profile sl_film_compile sl_gui_find_item sl_gui_find_item_mut sl_gui_handle_event sl_gui_init sl_gui_render sl_profile_load_file sl_raw_develop_film_to_jpeg strlen` |

## Release smoke / manifest integrity (independent staging)

To avoid conflicting with the release worker, staging used a temp dist and did
not copy into `release/host/v0.1.0-alpha/`:

```bash
python3 tools/build_host_release.py --skip-build --skip-tests --no-release-copy --dist /tmp/sl_verify_dist
python3 tools/smoke_host_release.py /tmp/sl_verify_dist/silver-lantern-v0.1.0-alpha-host-linux-x86_64
```

Staging summary: 42 components, manifest SHA-256 `928e03371a08df73a8be8e83d58f04751fe5e3574378859f3a54aa48e54053ce`, SHA256SUMS SHA-256 `ac8153b125af8ef3b9e53f1e50d1d8946c842b6925c7de72ede5daa53d3801e7`.

Smoke result: **PASS** (`required files`, `manifest integrity`, `sha256sums integrity`, `capability boundary`, `cli smoke`).

## Evidence limits

- Host/WSL verification only; no camera execution claims (`[EXEC]`/`[FEAT]`/`[PHOTO]` not established by this pass).
- Genuine RAW validation used four private EOS 30D CR2 fixtures; not exhaustive coverage of all camera modes/settings.
- Staged smoke used existing rebuilt engine binaries (`--skip-build --skip-tests`) to avoid duplicating release infrastructure; final reproducible packaging should be performed by the release worker with full release metadata and inclusion of completed host alpha/latest integrated master changes.
- Dirty pre-existing worktree changes were not reverted or committed.
