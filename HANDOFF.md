# Expanded offline EOS 30D interface

## Assignment and checkout

Build a separately testable offline Silver Lantern camera interface from the existing six-tile GUI and R-78 architecture. Cover all six pages, physical dial navigation, setting edits, contextual help, capability gates, processing and failure states, a simulator, screenshots and automated navigation/rendering tests. Preserve Canon command handling, display ownership, capture priority and the minimal R-78 panel. Native startup, recovery, deployment and release gates are outside this assignment.

- Base `96176b6aba12b7e2494b84a06c4ded45b96a3e89`
- Branch `gui/r78-offline-ui-f427`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/r78-offline-ui-f427`
- Scope includes this handoff, a standalone component and its host simulator/tests, shared immutable GUI content and host verification evidence. The main checkout has pre-existing changes.

## Checkpoint 1 — baseline

Verified with native Windows Git in the main checkout and again in the new worktree:

```powershell
git branch --show-current
git worktree list
git status --short --branch
git rev-parse --verify '96176b6^{commit}'
```

Result: the isolated branch starts clean at the requested SHA. No deployment or hardware operations. Existing GUI model has all six setting catalogs and help. Its renderer targets 320 × 240. R-78 uses a much smaller guest window, forwards all commands and dismisses on loss of eligibility. The full-screen grant here is a simulator input for later integration. Use the Quick Control Dial and SET for navigation, an on-screen Back entry, and JUMP for open/close. MENU, shutter and other stock commands retain their stock behavior.

Next: implement the compact model, host ownership boundary and bounded renderer. Then exercise stock/capture interruption, every page, processing/error recovery and rendering. Record commands, evidence and remaining limitations here after each milestone.


## Checkpoint 2 ? shared catalog and artwork

Moved the immutable definitions out of the reference GUI translation units into private shared headers. The reference GUI still compiles with the same data and panel routine. Independent host regression and native image identity passed using WSL Bash:

```sh
make -C gui test controls
OUT=/tmp/f427-r78 bash payload/r78/build.sh
sha256sum /tmp/f427-r78/r78.{bin,elf}
```

All reference GUI and coexistence tests passed, including 16/16 rejected regression mutants. With arm-none-eabi-gcc 13.2.1 the R-78 BIN and ELF match the published baseline SHA-256 values exactly, e345096cf0e1457c125d1f5502d3fcb6972856f1954edd235660ea72bb1acec9 and 38f99b1f22d403efda8e8f9aa29209e269139e0d286b07f4db6c5bd94e46bd89. Next: consume those same assets in the offline model and renderer.

## Checkpoint 3 ? interactive component and host boundary

The new C component uses 64 bytes for navigation, tentative and committed recipe values, work status, and the completed test strip. The renderer emits packed 4bpp rows and tracks vertical damage. The host adapter alone owns the simulated stock state, the display grant, the framebuffer, and the monotonic window ticket. Capture or window loss drops a draft and pending work. Recipe values survive reopening. Develop can apply the chosen contrast to a 16-step synthetic reference in four bounded increments. A missing reference enters a recoverable error state.

WSL commands just run:

```sh
make -BC gui/offline all build/test_ui
gui/offline/build/test_ui
python3 gui/offline/simulator.py --events jump --png /tmp/f427-home.png
python3 -c 'import tkinter as t; from PIL import ImageTk; w=t.Tk(); w.withdraw(); print(w.tk.call("info","patchlevel")); w.destroy()'
```

Result: 200 incremental displays match fresh full renders, including all settings, draft/save, scrolling, denied draws and stale tickets. Ui = 64 bytes, packed row = 160 bytes. The headless simulator emitted Home and counted the JUMP once; Tk 8.6.14 can open on WSLg. The shared-assets checkpoint 4972039 is confirmed on origin. Next: add independent host routing and screenshot oracles, exercised negative controls, and test the normal interactive entry point. Finish documentation, verify and push.

## Checkpoint 4 ? end-to-end simulator and evidence

Completed the six pages, host stock/guest adapter, interactive Tk simulator and headless command path. The test oracle includes 13 native-size LCD PNGs under docs/evidence/r78_offline_ui/. Tests open every page, edit or inspect every setting, and compare incremental output against a fresh render after each event. Stock/capture tests exercise MENU, playback JUMP, both dials, half/full shutter, LCD, hold, shutdown, window revocation and interrupted processing. Mutation builds must first compile, then fail at the expected assertion.

```sh
make -BC gui/offline screenshots test
make -BC gui/offline test controls
make -BC gui/offline BUILD=/tmp/f427-second all
cmp /tmp/f427-second/libslui.so gui/offline/build/libslui.so
python3 gui/offline/test_simulator.py --library /tmp/f427-second/libslui.so --window
(cd gui/offline && cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer ui.c draw.c test_ui.c -o /tmp/f427-abi/checked && /tmp/f427-abi/checked)
```

Results: 200 incremental/full comparisons, 13 exact pixel baselines, 9/9 mutants rejected, Tk keyboard/capture timer test passed on WSLg, ASan/UBSan passed. Host GCC 13.3.0 produced identical libraries in two output directories, SHA-256 a93d056bc21954e19bfedcca2741a64d825599d2f755754e41ff9c127dcfda0e. ARM object sizing flagged a 312-byte static draw frame including the borrowed packed row. Next: finish the rendering resource review, document the integration budget and run final regressions. The original R-78 native qualification and physical release decisions still govern the camera.

## Final checkpoint ? verified for offline use

The simulator and 13 screenshot baselines are in checkpoint `91bb01f`, confirmed on origin. Final review moved the 160-byte work row to caller-owned scratch, cached each setting across its scanlines, and removed postponement of stock capture ticks during repeated dial events. The ARM compiler reports a 128-byte largest static frame, down from 312 bytes. The simulator entry point is now `gui/offline/camera_sim.py` to coexist with the original Python simulator package. The [component guide](gui/offline/README.md) gives operator instructions and the API contract.

### Final verification commands

Run in WSL Bash from the isolated worktree root unless marked Windows.

```sh
make -BC gui/offline all test controls
make -BC gui/offline BUILD=/tmp/f427-final all
cmp /tmp/f427-final/libslui.so gui/offline/build/libslui.so
sha256sum /tmp/f427-final/libslui.so
python3 gui/offline/test_simulator.py --library /tmp/f427-final/libslui.so --window
make -BC gui test controls
make -BC runtime -j4 test
make -C runtime normal-input normal-input-controls
OUT=/tmp/f427-final-r78 bash payload/r78/build.sh
sha256sum /tmp/f427-final-r78/r78.{bin,elf}
cd gui/offline
mkdir -p /tmp/f427-abi
cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer ui.c draw.c test_ui.c -o /tmp/f427-abi/checked
/tmp/f427-abi/checked
for source in ui draw; do
    arm-none-eabi-gcc -Os -std=c99 -march=armv5te -marm -mfloat-abi=soft -ffreestanding -fstack-usage -Wall -Wextra -Werror -c "$source.c" -o "/tmp/f427-abi/$source.o"
done
arm-none-eabi-size /tmp/f427-abi/{ui,draw}.o
cat /tmp/f427-abi/{ui,draw}.su
```

Windows PowerShell from the worktree root:

```powershell
python -m pytest -q simulator/tests gui/offline/test_simulator.py
git diff --check 96176b6
git status --short --branch
git rev-parse HEAD
git ls-remote --heads origin gui/r78-offline-ui-f427
```

Final results: 200 incremental/full comparisons; 13 exact screenshot matches; 9/9 intentional component regressions rejected. The WSLg window test passed, including focus/navigation and a completed capture during repeated dial input. Original GUI, runtime, input suites and 52 original Python tests passed. WSL Python had no pytest installation, so Windows Python ran the original pytest suite. ASan/UBSan passed. The final duplicate host builds matched at f365f4c98acaa2e78c396d5c7b8f4775919113ffe7ed8434325a09adbe1519e0. Native BIN and ELF matched the hashes recorded in checkpoint 2. [Verification ledger](VERIFICATION.md#expanded-six-tile-interface-src-host)

### Ownership and next actions

Owned paths: `gui/offline/`, `gui/sl_gui_catalog.h`, `gui/sl_gui_bitmaps.h`, `gui/sl_gui_model.c`, `gui/sl_gui_render.c`, `gui/Makefile`, `docs/evidence/r78_offline_ui/`, `PROJECT_STATE.md`, `VERIFICATION.md` and this handoff. To resume, compare the local HEAD and remote branch using the Git commands above and run `make -C gui/offline test controls`. Launch with `make -C gui/offline simulator` and JUMP.

The assigned offline work is complete. Later integration must resolve code/catalog placement (18,209 B unlinked objects versus 1,384 B remaining native reserve), actual guest window size, palette mapping, stock input coexistence and callback timing. All stock devices, capture phases and full-window grant are simulated here. Native startup, recovery, photography and both release gates are outside this component. No deployment or physical operation was performed.

The final Tk check also focuses the SET widget before pressing the shutter shortcut. The capture starts with exactly one added stock command. Focused-widget keyboard routing, continuous dial traffic, and all final pixel/negative controls passed with the same host library hash.

# Silver Lantern storage handoff

## Assignment

Resolve offline-verifiable camera CF storage and resource arbitration at
`96176b6aba12b7e2494b84a06c4ded45b96a3e89`. Provide independent components for
original CR2 reads, separate developed outputs, recoverable settings and
interrupted work. Keep the minimal R-78 runtime disconnected and preserve the
photography freeze, startup architecture, recovery implementations and release
gates. Camera work is out of scope.

- Branch `platform/cf-storage-offline-0bb2`
- Worktree `C:/Users/Ari/.t3/worktrees/silver-lantern/cf-storage-offline-0bb2`
- Owned paths `runtime/sl_cf_policy.c`, `runtime/sl_cf_policy.h`,
  `runtime/test_cf_policy.c`, `runtime/controls_cf_policy.sh`, `runtime/Makefile`,
  `docs/CF_STORAGE_POLICY_30D.md`, `PROJECT_STATE.md`, `RESEARCH.md`,
  `RISK_REGISTER.md`, `ROADMAP.md`, `VERIFICATION.md`, `HANDOFF.md`.

## Findings and implementation

- `RESEARCH.md` §4b′/§4i, `docs/PLATFORM_ADAPTER_CF.md` and
  `docs/R78_COEXISTENCE_30D.md` identify the Canon FIO wrappers, `SRec_Cf`
  priority 25 and the R-78 capture flag sample. No stock card lock, sync or
  atomic publication primitive is established. Sampling capture idle cannot
  show CF recording complete or prevent another recording during a call.
- The new policy reuses the CF adapter bounds, existing status and operation
  types, and the current settings codec and A/B filenames. It treats the old
  guest-side queue as a separate implementation.
- Every backend operation needs a fresh proof of a usable mount generation
  and stock recording/shutdown exclusion. The caller owns a dedicated
  workspace with bounded I/O and at most one original and an output handle
  or one settings handle. There is no deferred data queue.
- An original is opened read-only through a constrained DCF path. Development
  uses an exclusive, private stage and publishes after encoder completion,
  sync and close through a no-replace operation. RAM-only cancel and stop
  leave interrupted stages quarantined for explicitly requested removal.
  Uncertain close and publication outcomes are surfaced to the caller.
- Settings scan both slots, write the alternate slot and recover the last
  valid sequence after torn saves. Ambiguous records and I/O errors stop
  selection and replacement.
- Host harness and six source mutation controls are available standalone and
  through the existing runtime Makefile test targets. The policy and ledgers
  record host evidence and retain all physical capability gates.

## Exact verification

Initial PowerShell inspection:

```powershell
git branch --show-current
git worktree list --porcelain
git status --short --branch
git rev-parse HEAD
git diff --check
git diff --quiet 96176b6 -- engine gui payload release runtime/sl_r78_30d.c runtime/sl_coexist.c runtime/sl_30d.c runtime/sl_store.c runtime/sl_fio.c
git ls-remote --heads origin refs/heads/platform/cf-storage-offline-0bb2
```

WSL from the worktree root:

```sh
fixture=/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/fixtures/canonraw/IMG_9955.CR2
sha256sum "$fixture"
CF_POLICY_CR2="$fixture" SL_TEST_CR2="$fixture" timeout 180 make -j4 -C runtime test
sha256sum "$fixture"
timeout 120 make -C runtime storage-policy-controls
timeout 180 make -C runtime controls
timeout 90 python3 -I tools/cf_readonly_check.py \
  /mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106

# Re-run the full mutation suite on WSL's local filesystem.
control_tree=$(mktemp -d)
trap 'rm -rf -- "$control_tree"' EXIT
git.exe archive 96176b6 | tar -xf - -C "$control_tree"
cp runtime/Makefile runtime/sl_cf_policy.c runtime/sl_cf_policy.h runtime/test_cf_policy.c \
   runtime/controls_cf_policy.sh "$control_tree/runtime/"
timeout 360 make -j6 -C "$control_tree/runtime" controls
rm -rf -- "$control_tree"
trap - EXIT

CF_POLICY_CR2="$fixture" ASAN_OPTIONS=halt_on_error=1 UBSAN_OPTIONS=halt_on_error=1 \
  timeout 90 make -C runtime HOST=build/cf-strict \
  CFLAGS="-O1 -g -std=c99 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize=shift-base -fno-omit-frame-pointer -no-pie" storage-policy

arm-none-eabi-gcc -O2 -march=armv5te -mfloat-abi=soft -ffreestanding \
  -std=c99 -Wall -Wextra -Werror -fstack-usage -Iengine/src -c runtime/sl_cf_policy.c \
  -o runtime/build/sl_cf_policy.arm.o
arm-none-eabi-gcc -O2 -march=armv5te -mfloat-abi=soft -ffreestanding \
  -std=c99 -Wall -Wextra -Werror -fstack-usage -Iengine/src -c runtime/sl_cf_policy.c \
  -o runtime/build/sl_cf_policy.repro.o
cmp runtime/build/sl_cf_policy.arm.o runtime/build/sl_cf_policy.repro.o
arm-none-eabi-size runtime/build/sl_cf_policy.arm.o
sort -k2,2nr runtime/build/sl_cf_policy.arm.su | head -8
sha256sum runtime/build/sl_cf_policy.arm.o

check=$(mktemp -d)
trap 'rm -rf -- "$check"' EXIT
mkdir "$check/base"
git.exe archive 96176b6 | tar -xf - -C "$check/base"
OUT="$check/base-image" bash "$check/base/payload/r78/build.sh"
OUT="$check/work-image" bash payload/r78/build.sh
cmp "$check/base-image/r78.bin" "$check/work-image/r78.bin"
cmp "$check/base-image/r78.elf" "$check/work-image/r78.elf"
! grep -Eq 'sl_cf_policy|sl_cf_develop|sl_cf_original|sl_cf_settings' "$check/work-image/r78.syms"
sha256sum "$check/work-image/r78.bin" "$check/work-image/r78.elf"
```

## Latest results

- Initial worktree and branch matched the requested base. Protected paths
  matched the base and the diff passed whitespace checks.
- Full host runtime regression passed with the genuine local 30D CR2.
  Standalone policy passed 24,088 assertions with that fixture. Its SHA-256
  before and after matched `faf0a01ba670f7f8eb987da053d70df543ca0c7d69b9fb2474f908deda9c9609`.
  The synthetic run passed 1,584 assertions. All six new mutation controls
  were rejected. The full standard control target passed from a WSL local
  export with the five current runtime files overlaid. It rejected all 105
  legacy mutants and six new ones. One deliberately broken JUMP mutant
  terminated and was counted as rejected by the existing harness. The four
  optional RAW-path mutants were skipped in the control run. The genuine RAW
  fixture ran in the positive runtime regression.
- The existing CF/ROM checker passed against the local 1.0.6 main firmware
  and updater, with 6/6 negative controls rejected.
- Host GCC 13.3.0 passed strict warnings and ASan/UBSan with shift-base turned
  off. The unrestricted UBSan run flagged the existing frozen
  `engine/src/fixed.h:19` negative signed shift.
- ARM GCC 13.2.1 compiled the isolated policy twice to identical objects.
  Text was 5,782 B with no static data/BSS. Largest isolated static frame was
  368 B. No camera stack or throughput claim is made. R-78 BIN and ELF were
  byte-identical to the clean base builds, with no storage policy symbols.

## Checkpoint and next actions

The implementation checkpoint `f174c14958290364246e75a9917301b09af5121e`
was committed and verified on the assigned remote branch. This follow-up
records the completed broader control run. Resolve its commit with
`git rev-parse HEAD` and compare it with the remote ref above.

The physical R-29 and Q5 gates still require interlock and shutdown evidence,
stable original selection, mount and fd identity, Canon status mapping,
private namespace and publication primitives, and real memory and timing
measurements. If the current mount disappears permanently, no safe close is
established for the old handles. They remain quarantined in the policy.
S05–S08, Q1–Q5, B-R2, the photography freeze and both release gates remain
in force. The policy has no camera backend or startup connection.
The branch is ready for coordinator review as a standalone offline component.
