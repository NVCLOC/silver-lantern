# Silver Lantern Negative (`.SLN`) — experimental host container

Lossless multi-exposure container for complete Canon EOS 30D CR2 files. It is an
**experimental host photography** format: it stores the camera's bytes unchanged and never
decodes, merges, tone-maps or recompresses them. Camera-side use is not claimed and nothing
here runs on the 30D.

Status: `[SRC]` `[HOST]` only. Frozen alpha and `docs/PHOTOGRAPHY_FREEZE.sha256` untouched.

## What it guarantees

- **Byte-exact originals.** Each exposure is the original CR2 byte stream. Extraction
  returns a file identical to the input (SHA-256 and `cmp` checked against the four genuine
  30D fixtures).
- **Capture metadata without effects.** A UTF-8 text block per exposure records the original
  file name and size, mtime, and the CR2's model, dimensions, bit depth, compression, WB,
  crop and RAW slice fields as parsed by `engine/src/cr2_meta.c`. No pixel is altered.
- **Per-exposure checksums.** SHA-256 of the payload and of the metadata block, stored in the
  record header and repeated in the index. A complete container is rejected if any of them
  disagree.
- **Indexed extraction.** A trailing index maps exposure numbers to record offsets and
  checksums. Extracting exposure *n* reads only that record; corruption elsewhere in the file
  does not block a healthy entry (the container as a whole still fails `validate`).
- **Incremental streaming writes.** Each exposure is written through a fixed 64 KiB buffer
  and flushed before the next. The header's COMPLETE flag and the index are written last.
- **Bounded RAM.** Peak RSS is ~3.5 MiB while packing and extracting four fixtures totalling
  ~32 MiB, independent of CR2 size and exposure count (the index is at most 64 entries).
- **Incomplete-container recovery.** A file torn at a record boundary, mid-payload, or in the
  trailer validates as `incomplete`; `recover` rebuilds a committed container from the
  records whose checksums pass, skipping a corrupt middle record and renumbering.
- **2–64 exposures.** Fewer than 2 or more than 64 is rejected; the writer removes its
  output on any handled failure.

## Format

All integers little-endian.

```
64-byte file header     "SLNEGv1\n" | version u16 | header size u16 | flags u32
                        index offset u64 | index length u64 | exposure count u32
                        reserved | CRC-32 (offset 56) | reserved
record (per exposure)   128-byte record header
                        "SLNEXP1\n" | version u16 | header size u16 | index u32
                        flags u32 | metadata length u32 | payload length u64
                        reserved u64 | SHA-256(payload) | SHA-256(metadata)
                        CRC-32 of the header (offset 104) | reserved
                        metadata text block
                        CR2 bytes
index                   "SLNIDX1\n" | count u32 | entry size u32 (96) | reserved
                        96-byte entries: record offset u64 | metadata length u32
                        index u32 | payload length u64 | SHA-256(payload)
                        SHA-256(metadata) | reserved
                        SHA-256 of the index header + entries
64-byte trailer         "SLNEND1\n" | index offset u64 | index length u64
                        count u32 | CRC-32 (offset 28) | reserved
```

The COMPLETE flag is set only after the index and trailer are flushed. Recovery scans records
from offset 64, trusting only fully present records whose metadata and payload checksums both
match. Presence-versus-absence is deliberate: a missing tail is a torn write and is
recoverable; a present but inconsistent index, record or payload is `invalid` and is not
silently repaired.

## Tools

```
make
SL_TEST_CR2_DIR=/path/to/cr2 make test    # genuine fixtures when available
make sanitize                             # ASan + UBSan

./sln pack out.sln a.CR2 b.CR2 [...]      # 2-64 exposures
./sln list out.sln
./sln validate out.sln                    # 0 complete, 1 incomplete, 2 invalid
./sln extract out.sln 2 out.CR2 [--meta out.txt]
./sln unpack out.sln outdir
./sln recover torn.sln fixed.sln
```

## Layout

- `sha256.[ch]` — self-contained SHA-256.
- `sln_format.[ch]` — writer, validator, indexed extractor, recovery scanner.
- `sln_cli.c` — the `sln` host tool.
- `tests/test_sln.c` — 389 checks with the four genuine 30D fixtures (321 without them):
  SHA vectors, 2/64/1/65 boundaries, byte-exact round trips, metadata, incremental layout,
  corrupted header/record/index/trailer/payload, trailing garbage, torn files at four
  positions, skip-and-renumber recovery, indexed extraction past a corrupt record, CLI paths,
  and peak-RSS bounds.

The metadata parser and container writer are host code; neither is compiled into the
camera runtime.
