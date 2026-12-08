# Silver Lantern v0.2.0-alpha (Canon EOS 30D 1.0.6, Route-B)

## Pre-Release Artifacts (Staged in `dist/silver-lantern-v0.2.0-alpha-eos30d/`)

| File | Size (bytes) | SHA-256 |
| --- | ---: | --- |
| `sl_q7_fat16.img` | 67,108,864 | `814fadbf9583b3cc447c335acc27eb365894c5e694ebd5c009f6eee190fec151` |
| `AUTOEXEC.BIN` | 7,724 | `d700bc02b7be86d8218cd35353c0798a94b79f6de7931fd61b1d02fe048f0521` |
| `SL/ENGINE.BIN` | 120,976 | `e84a8fda7d8e7d24268b885f0fdd26601774c58c8666c7cfe2c27c71165981fd` |

## Flashing Instructions (CF Card)

1. Prerequisite: EOS 30D 1.0.6 with bootflag enabled (Q2).
2. Flash `dist/silver-lantern-v0.2.0-alpha-eos30d/sl_q7_fat16.img` to your CF card using Win32 Disk Imager (Windows) or `dd if=sl_q7_fat16.img of=/dev/sdX bs=1M status=progress && sync` (Linux).
3. Verify card read-back matches `sl_q7_fat16.img` SHA-256.
4. Insert CF card into EOS 30D and power on. Press `MENU` -> `DELETE` (or `JUMP`) to open Silver Lantern.
