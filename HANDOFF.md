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
