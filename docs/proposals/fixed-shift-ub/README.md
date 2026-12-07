# Proposal: remove signed left shifts from the Q16.16 helpers

**Status: proposal only, not applied.** `engine/src/fixed.h` is byte-identical
to the frozen baseline. This directory is a separate review unit: one patch,
one equivalence harness and one A/B check. It is not part of any build target
and does not connect to the R-78 runtime or the CF storage policy.

Base: `96176b6aba12b7e2494b84a06c4ded45b96a3e89` (the CF storage branch base).
Evidence tags: [SRC] [HOST]. No camera, card or photography claim is made.

## Finding

The strict sanitizer build recorded in `VERIFICATION.md` stops on the first
settings save. GCC 13.3.0, `-O1 -fsanitize=undefined -fno-sanitize-recover=all`:

```text
engine/src/fixed.h:19:59: runtime error: left shift of negative value -4
    #0 fx_from_int        engine/src/fixed.h:19
    #1 validate_recipe    engine/src/config.c:108
    #2 sl_config_validate engine/src/config.c:142
    #3 sl_config_serialize engine/src/config.c:288
    #4 sl_cf_settings_save runtime/sl_cf_policy.c:401
    #5 settings           runtime/test_cf_policy.c:418
    #6 main               runtime/test_cf_policy.c:522
```

`validate_recipe()` evaluates `fx_from_int(-4)` and `fx_from_int(-1)` as clamp
bounds on every call, so any validated configuration reaches the undefined
shift. The same header is used by the negative deltas in `denoise.c`,
`film.c`, `grain.c`, `simulator.c` and `runtime/sl_denoise_stream.c`, and
`fx_div()` receives negative accumulators from `expo.c`.

C99 6.5.7p4: for `E1 << E2`, an unsigned `E1` is reduced modulo one more than
the maximum value of the result type. A signed `E1` is defined only when `E1`
is nonnegative and `E1 * 2^E2` is representable; otherwise the behaviour is
undefined. `fx_from_int(-4)` shifts a negative signed value, so it is
undefined regardless of the machine's shift instruction.

The compiler currently emits the expected two's-complement result, which is why
no wrong image has been observed. That is not a guarantee: undefined behaviour
allows the optimizer to assume the input is nonnegative or the result is
representable. The frozen code has no such assumption today, but the guarantee
is not in the language. A sanitizer or future compiler is entitled to change
the result.

## Proposed correction

Replace the three shifts with multiplication by the already defined `FX_ONE`
constant in 64-bit arithmetic. The patch is `fixed-shift.patch`:

| Helper | Before | After |
|---|---|---|
| `fx_from_int` | `v << FX_SHIFT` | `(fx_t)((int64_t)v * FX_ONE)` |
| `fx_from_num_den` | `((int64_t)n << FX_SHIFT) / d` | `((int64_t)n * FX_ONE) / d` |
| `fx_div` | `((int64_t)a << FX_SHIFT) / b` | `((int64_t)a * FX_ONE) / b` |

Why this form:

- Every `int32_t` operand fits in `int64_t` after scaling: the largest magnitude
  is `2^31 * 2^16 = 2^47`, below `INT64_MAX`. The multiplication cannot
  overflow, so the expression is fully defined.
- The integer quotient and its truncation direction are unchanged. For the
  quotient result to be a valid Q16.16 value it must fit `fx_t`; in that range
  the final conversion is exact and fully defined.
- Out-of-range results (for example `fx_from_int(40000)`) were already outside
  the Q16.16 domain and were undefined before. They now become an
  implementation-defined conversion, which on the supported GCC/two's-complement
  targets preserves the current wrapped value. This is a strictly smaller
  undefined-behaviour surface, not a new contract for invalid inputs.
- No unsigned shift is used, so the change does not depend on the
  implementation-defined conversion of a large unsigned value.

`fx_to_int`, `fx_round` and `fx_mul` are not changed. Their right shift of a
negative value is implementation-defined in C99 6.5.7p5, not undefined; all
supported compilers implement it as an arithmetic shift, and changing it would
alter behaviour rather than remove UB. `fx_round`'s `v + FX_HALF` can still
overflow for `v` near `INT32_MAX`, and `fx_from_num_den`/`fx_div` keep their
existing divide-by-zero contract; both are separate input-domain questions.

## Audit of other left shifts

A bounded scan of `engine/src`, `gui` and `runtime` found these related sites.
They are deliberately **not** in this patch; each needs its own decision.

| Site | Assessment |
|---|---|
| `engine/src/color.c:45` `(int64_t)v << FX_SHIFT` | `v` is `uint16_t`, cast to `int64_t` before the shift. The product is at most `2^32`, so the shift is defined. No change. |
| `engine/src/profile_io.c:20` `ip << FX_SHIFT` | `ip` is a nonnegative `long`. On a 32-bit target (`long` is 32 bits on ARM), any parsed integer above 32767 overflows a signed 32-bit result: UB. A correct fix needs a range decision (reject, clamp or saturate) for profile values, not only a cast. |
| `engine/src/raw_dev.c:162,164` `(long)m->wb[0] << 16` | The maker-note validator permits `g` up to 4096 and `r` up to `g * 8 = 32768`. On a 32-bit `long`, `32768 << 16` is not representable: UB. Real 30D values are far below this, but the parser bound allows it. A fix must also handle the Q16.16 result range. |
| `engine/src/jpeg.c:184`, `engine/src/lj92.c` code shifts | Nonnegative bounded counters and bitstream fields, guarded by their parsers. No negative or overflowing shift found in the audited paths. |

These two 32-bit positive-overflow sites are latent, not observed by the current
UBSan run because `profile_io.c` and `raw_dev.c` are not linked into the
standalone policy test. ARM GCC 13.2.1 reports `__SIZEOF_LONG__` as 4 for this
target, so both shifts are evaluated as signed 32-bit. They should be tracked
separately rather than folded into a numeric-helper correction.

## Verification

`docs/proposals/fixed-shift-ub/check.sh` requires a genuine EOS 30D CR2 and
performs an A/B run without touching the frozen tree:

1. Builds the unmodified header with strict UBSan and requires the policy test
   to fail at `fixed.h:19` (negative control).
2. Applies the patch only to a temporary copy and requires the same test to
   pass all 24,088 assertions with the genuine fixture.
3. Builds `test_fixed_shift.c` against both headers and requires byte-identical
   output digests over 3,173,049 cases, including negative `fx_from_int`,
   `fx_div` and `fx_from_num_den` inputs and their 32-bit edge values.
4. Runs the patched harness under strict UBSan.
5. Re-hashes `engine/src/fixed.h` and the fixture and requires both unchanged.

Recorded result on 2026-12-02 (GCC 13.3.0, ARM GCC 13.2.1 available):

```text
1. unmodified strict-UBSan control (must fail): left shift of negative value -4 at fixed.h:19
2. patched strict-UBSan policy test: CF policy: 24088 assertions, zero failures (genuine fixture original)
3. equivalence harness: fixed-shift proposal: 3173049 cases, digest 7b33129d
4. patched equivalence harness under strict UBSan: pass
OK: proposal verified; frozen engine unchanged (7b32047d813e96bf52d2a29d3c447b8e03ff32213310c8cc0b03e312062e785c)
```

Reproduce from WSL:

```sh
CF_POLICY_CR2=/absolute/path/to/30D.CR2 \
  bash docs/proposals/fixed-shift-ub/check.sh
```

## Before this can be merged

- Apply the patch to `engine/src/fixed.h` as an explicit photography re-freeze
  with a recorded rationale. `fixed.h` is a dependency of the frozen
  film/colour/RAW sources even though it is not itself one of the 37 manifest
  entries; changing it needs the same approval as the manifest files.
- Run the full host engine suite (`engine/tests/run.py`), the runtime
  `test`/`controls` targets on both host and ARM, and confirm the ARM
  cross-build and stack usage are unchanged.
- Obtain reviewer sign-off on the two latent 32-bit overflow sites above; they
  remain out of scope here.
- Do not apply this patch to the qualification image or any camera artifact.
  Storage, photography and release gates are unaffected by this proposal.

## Files

- `fixed-shift.patch` — three-line correction against `engine/src/fixed.h`.
- `test_fixed_shift.c` — deterministic equivalence harness, no build wiring.
- `check.sh` — A/B sanitizer and equivalence check, disposable temporary tree.
