# EOS 30D offline CF storage policy

**Evidence** [SRC] [HOST], from `96176b6`. The policy in
`runtime/sl_cf_policy.[ch]` has an independently runnable host test. The
qualified minimal R-78 image contains no storage policy or backend.

## Canon evidence

- EOS 30D 1.0.6 has normal-context FIO wrappers for read-only open, create,
  read, write, seek, close, size and remove. The wrappers return fd, count,
  or an error. They take no shared card lock. The updater has no mounted
  filesystem. See [RESEARCH §4b′ and §4i](../RESEARCH.md) and
  [the existing CF adapter](PLATFORM_ADAPTER_CF.md).
- `SRec_Cf` runs at priority 25. The R-78 low-nibble `0xD` sample is from
  `CaptureEventFlag` at `0x286E0` and is suitable for parking its display.
  It provides no proof that stock CF queues, driver writes and writeback
  have drained. Samples of the shutdown words have the same limitation
  for granting an operation across its full lifetime. See
  [R-78 capture and shutdown policy](R78_COEXISTENCE_30D.md#capture-and-shutdown-policy).
- `sl_fio` maps flat SL names into a private root. `sl_store` can defer guest
  writes and detect an observation delivered during a call. R-29 requires
  the recording task and guest to obey the same interlock before a call
  starts. The standalone policy accepts only an explicit grant as its
  authority for each backend operation.

## Operation and recovery contract

- A single serialized caller owns the policy and its dedicated workspace for
  one mount generation. The backend must assign the private directory to that
  owner across operation boundaries and keep original and private handles
  stable across grants. A grant certifies that the mounted generation still
  matches and excludes stock recording and shutdown until its operation
  returns. If a grant is denied, the backend performs zero file operations.
  The gate applies to reads, capacity checks, closes and removal as well as
  writes. The backend may not reenter the policy from inside a grant.
- An original requires a trusted, complete selection and an uppercase DCF
  path of the form `A:/DCIM/###CCCCC/CCCC####.CR2`. It is opened read-only.
  The policy uses positional reads up to 4,096 bytes within the FIO signed
  offset range. It has no generic path-based write or remove API.
- Development owns at most one original and one output. A caller supplies the
  encoder's workspace requirement and a hard output-byte ceiling. Missing
  capacity or workspace proof prevents creation. Actual writes enforce the
  ceiling and report short or partial writes. The capacity check is a snapshot
  and the backend must still handle exhaustion if stock consumes space later.
- A nonzero 32-bit ID gives the exclusive stage `A:/SL/XXXXXXXX.TMP`. Once the
  encoder reports completion, the policy closes the original, syncs and closes
  the stage, then requests atomic no-replace publication as `XXXXXXXX.JPG` in
  the same directory. A stock refusal between those steps leaves the phase
  available for retry. A backend write, sync or close failure aborts
  publication. Once publication is attempted it is never replayed
  automatically. An ambiguous result is returned to the caller as untrusted.
  A successful publish requires durable namespace publication from the
  backend. Image encoding and validation belong to the caller.
- Cancel or stop only latches state in RAM. Reaping closes owned files under
  fresh, same-generation grants. If a close has an uncertain outcome, the
  backend must report whether the file handle was released. If the original
  generation cannot be safely serviced, ownership stays recorded and further
  access stays blocked. A later session can discard a known stage ID with an
  explicit guarded operation, leaving existing JPEGs and originals alone.
  Interrupted stages are never resumed or auto-published. The implementation
  has no deferred writes, waits, automatic sweeps, or forced teardown.
- Settings use the existing versioned codec and `SLCFG.A` / `SLCFG.B`. Load
  selects the highest sequence with a valid whole record. With two missing or
  corrupt slots it returns defaults and the corresponding status. An uncertain
  I/O result, unsupported schema or tied valid sequences stops selection and
  saving. Save rescans both slots, writes only the alternate and requires
  sync and a confirmed close. A partial save leaves the older slot available.
  A failed sync or close can leave a fully valid newer record, which the next
  scan can recover. Sequence exhaustion refuses another save. Each settings
  transfer uses at most 16 reads or writes on that slot, with a new grant for
  each operation. Settings require 4,097 bytes of dedicated scratch.
  Development holds no settings handle and the policy retains no payload bytes.

## Physical capability gates

| Gate | Evidence still needed |
|---|---|
| All card I/O (R-23, R-29, R-32, R-44, Q5) | Normal-context attachment plus an ordering or exclusion mechanism honored by `SRec_Cf`, other stock card users and shutdown through the operation. Establish how it proves CF completion across single, burst and RAW+JPEG capture, including outstanding driver work and card removal, and measure the worst-case hold and teardown latency. |
| Original access (R-30) | A supported way to select a completed original and retain its identity, mount generation and stable read handle, including across a new shot and media removal. Establish Canon status and handle-release mapping. |
| Private writes and recovery (R-30, R-35, R-46, R-47) | Prove isolated directory provisioning and aliases, capacity reporting, exclusive create, durable file and directory sync, and atomic no-replace publication. Verify media-loss and power-loss outcomes on the actual stack. |
| Runtime resources (R-24, R-28, Q5) | Measure available private arena, stack and timing with the approved workload and live Canon tasks. The host workspace and I/O bounds specify policy limits. |

S05–S08, R-29 and the R-78 Q1–Q5 and B-R2 release boundary remain in force.
The photography engine, startup route and recovery payloads are outside this
component. No camera backend or release artifact is supplied.

## Host reproduction

From WSL in the isolated worktree:

```sh
make -C runtime storage-policy storage-policy-controls
CF_POLICY_CR2=/absolute/path/to/30D.CR2 make -C runtime storage-policy
```

The tests use real Linux files in a temporary directory and a model grant
provider. The optional genuine CR2 is copied, read byte-for-byte through
the policy before and after development and interruption scenarios, and
compared with the fixture. The test payload exercises byte transport and
publication. Physical storage semantics and encoder quality require their
own evidence.
