# EOS 30D portable CR2 correction handoff

## Assignment

Propose a bounded-memory replacement for the frozen camera pipeline’s two-component CR2 slice reconstruction. Use the validated desktop correction at `e25c033` as a reference. Verify full RAW samples and developed images against genuine EOS 30D fixtures and independent decoders, run negative controls and ARM builds, account for memory, then commit and push. Coordinator approval is required before re-freezing. Preserve the existing freeze manifest, baseline and release artifacts. No camera deployment.

- Base `96176b6aba12b7e2494b84a06c4ded45b96a3e89`
- Branch `photo/30d-cr2-slice-proposal-68b4`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/30d-cr2-slice-proposal-68b4`

## Discovery and design

- Verified the branch, isolated worktree and clean baseline with `git branch --show-current`, `git worktree list` and `git status --short --branch`.
- `git show e25c033:desktop/native/cr2_frame.c` and `git show e25c033:docs/DESKTOP_PIPELINE.md` describe two full-height 1798-sample slices, SensorInfo geometry and the CFA alignment. The desktop correction allocates a full sensor frame.
- The portable design uses two entropy cursors. The second cursor advances over the left slice in bounded steps, preserving bit and predictor state. The two cursors then emit paired slices in sensor row order, with three rows for demosaic and a bounded file window per cursor.
- Four private 30D fixtures are available read-only in the main checkout’s `artifacts/fixtures/canonraw/` directory. Keep fixture bytes and generated validation output out of Git.

## Open work and next actions

- Coordinator review and explicit R-38 approval are pending. The proposal does not change the release or freeze manifest. Physical CF timing, camera heap occupancy and task-stack headroom remain open.
- The proposal is for the verified full-RAW EOS 30D layout. Other sliced CR2 profiles and restart markers require separate evidence.

## Completed changes and latest results

- Product changes in `runtime/sl_cr2src.{c,h}`, `runtime/sl_runtime.c` and `engine/src/cr2_meta.c`. The right cursor primes incrementally, then both cursors emit stored sensor rows. Three rows feed the even-aligned crop. Trailing masked samples and EOI are checked before the last output row.
- Changed the ARM alpha, freestanding and runtime Makefiles to compile the two changed runtime modules with `-Os`. The text is 196,556 B with 52 B headroom. The other structural gates pass. The freeze gate rejects the three expected frozen source changes. The baseline gate passes with 37 matching hashes.
- Test changes in `runtime/test_{cr2_slice,cf,runtime}.c`, `runtime/controls.sh`, `tools/check_30d_cr2_slice.py`, `tools/resource_probe.c` and `tools/resource_report.py`. The core check passes for all four fixtures, the 13 malformed-input, I/O or source-mutation controls, short reads, and the one-byte-short arena. All 22 runtime mutants report assertion failures. Host runtime tests pass, including 483 runtime, 502 adapter, 567 CF, 1,508 integrated, 84 lifecycle and 204 GUI checks. Engine tests with the genuine 12-bit fixture pass (191 + 654 + 392 + 154 + 16). No 14-bit fixture was used.
- Under qemu-arm, the raw and RGB streams are byte-identical to host for IMG_8676. The alpha runs 90 checks per platform and produces identical chart, LCD and RAW JPEG artifacts. The freestanding gate passes 50 checks, including two reproducible builds and host transcript/frame parity. ARM compiler is `arm-none-eabi-gcc 13.2.1 20231009` (package `15:13.2.rel1-2`).
- Reproducible linked alpha ELF SHA-256 `a8805d2ac8a1695d905b2885b5c7f975c7d3d4a5ff84435bd1d769f11d58c225`. Freestanding ELF SHA-256 `df98c650b853cd5e14894d47e1fd309b0cbd8831583a52ad2d5a3d4276fa231a`. The emulated RAW JPEG begins `0e8247f37ea832e5`.
- The [proposal](docs/CR2_30D_PORTABLE_PROPOSAL.md), [verification ledger](VERIFICATION.md) and [photography state](docs/PHOTOGRAPHY_STATE.md) record the evidence and approval boundary.

| Private fixture | SHA-256 |
|---|---|
| IMG_8676.CR2 | `69fbd7cb2c9837566a84c6e1619a76ae4c522ea6f5d9baaa0dac46dfb9d5c205` |
| IMG_9013.CR2 | `a5ff14953265cf054886e356f7eeeba93283bdf4bc8ba4b80d212456f61bc57e` |
| IMG_9955.CR2 | `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609` |
| IMG_9963.CR2 | `9bd8da31199d8959253c23435f872b3865c96d931564e6d579c6bebec61c20f9` |

## Reproduction commands

Run from the isolated worktree with WSL Bash. Use a fresh run directory for private derivatives. In this session logs and outputs were kept under `/root/.local/share/sl-cr2-68b4`.

```bash
fx=/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/fixtures/canonraw
work=/root/.local/share/sl-cr2-68b4
mkdir -p "$work"
python3 -m venv --system-site-packages "$work/venv"
"$work/venv/bin/pip" install --no-deps rawpy==0.24.0
OMP_NUM_THREADS=2 "$work/venv/bin/python" -u tools/check_30d_cr2_slice.py --arm "$work/qualified" \
    "$fx"/IMG_{8676,9013,9955,9963}.CR2
export SL_TEST_CR2="$fx/IMG_8676.CR2"
export SL_TEST_CR2_RGB="$work/qualified/IMG_8676/desktop.rgb"
make -C engine test
make -C runtime -j6 all arm
make -C runtime test
bash runtime/controls.sh
make -C arm_alpha -j6 check CR2="$SL_TEST_CR2"
make -C arm_alpha gate  # expected nonzero on the unchanged photography freeze gate only
make -C arm_alpha -j6 arm BUILD=build-cr2-repro
cmp arm_alpha/build/sl_alpha.elf arm_alpha/build-cr2-repro/sl_alpha.elf
sha256sum arm_alpha/build{,-cr2-repro}/sl_alpha.elf
make -C arm_alpha/freestanding -j6 check
python3 tools/freestanding_check.py --gate-only
python3 tools/resource_report.py --json "$work/resources-final.json"

mkdir -p "$work/arm-probe-card"
cp engine/profiles/*.film "$work/arm-probe-card/"
arm-none-eabi-gcc -march=armv5te -marm -mfloat-abi=soft -O2 -std=c99 \
    -ffunction-sections -fdata-sections -DSL_ENGINE_NO_HOST_IO \
    -Iruntime -Igui -Iengine/src -Iengine -Ipayload/text --specs=rdimon.specs \
    -no-pie -Wl,--gc-sections -o "$work/resource-probe.elf" \
    tools/resource_probe.c runtime/sl_simpf.c \
    arm_alpha/build/{sl_runtime,sl_cr2src,sl_input_30d,sl_input,sl_gui_model,sl_gui_render,sl_denoise_stream,jpeg,film,color,grain,profile_io,config,raw_dev,cr2_meta,lj92}.o -lm
cp "$SL_TEST_CR2" "$work/probe-input.CR2"
qemu-arm -cpu arm926 "$work/resource-probe.elf" "$work/arm-probe-card" "$work/probe-input.CR2"

mkdir -p "$work/baseline"
git.exe archive 96176b6 | tar -x -C "$work/baseline"
make -C "$work/baseline/arm_alpha" -j6 arm gate
```

The candidate has no changes under `release/` or to `docs/PHOTOGRAPHY_FREEZE.sha256`. Check
with `git diff --exit-code 96176b6 -- docs/PHOTOGRAPHY_FREEZE.sha256 release`. The push target
is `origin/photo/30d-cr2-slice-proposal-68b4`. The next coordinator action is to review the
proposed replacement and decide whether to authorize the re-freeze.
