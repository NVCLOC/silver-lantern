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
