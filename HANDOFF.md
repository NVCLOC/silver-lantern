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
