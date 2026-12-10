#!/usr/bin/env python3
"""fir_build.py — assemble a custom (volatile) EOS 30D FIR from a payload binary.

Follows the fw2 container + the 350D/5Dc custom-code precedent: reuse the official
1.0.6 header (ModelID 0x80000234), put our payload where the flasher goes (it loads at
0x00800000, see HARDWARE_MAP §3), fix the data-section offset + whole-file checksum,
then encrypt with the DIGIC II fw2 keys so the camera's bootloader can decrypt it.

Usage:
  fir_build.py <official_decrypted.fir> <payload.bin> <k1.bin> <k2.bin> <out.fir> [version]

No Canon firmware bytes are embedded in this file; the header template and keys are read
from the operator's own files at runtime. GPLv2. Part of Silver Lantern.
"""
import struct, sys

def build(official_dec, payload, k1, k2, version=b"1.0.6"):
    if len(official_dec) < 0x30:
        raise ValueError("template FIR is shorter than the 0x30-byte header")
    if struct.unpack_from("<I", official_dec, 0x24)[0] != 0x30:
        raise ValueError("template FIR does not carry the 0x30 header marker at 0x24")
    if not payload:
        raise ValueError("empty payload")
    if not k1 or not k2:
        raise ValueError("empty FIR key file")
    header = bytearray(official_dec[:0x30])          # ModelID @0x00, 0x24=0x30, etc.
    header[0x10:0x20] = (version + b"\0" * 16)[:16]  # version string @0x10
    data_off = 0x30 + len(payload)                   # flasher = our payload; empty data section
    struct.pack_into("<I", header, 0x28, data_off)

    dec = bytearray(header) + bytearray(payload)
    s = sum(b for i, b in enumerate(dec) if i not in (0x20, 0x21, 0x22, 0x23))
    struct.pack_into("<I", dec, 0x20, (~s) & 0xFFFFFFFF)   # whole-file checksum @0x20

    enc = bytearray(dec)                              # encrypt from 0x20 (first 0x20 plaintext)
    for n in range(0x20, len(enc)):
        i = n - 0x20
        enc[n] ^= k1[i % len(k1)] ^ k2[i % len(k2)]
    return bytes(enc), data_off

def roundtrip_ok(official_enc, k1, k2):
    """Prove the crypto+checksum pipeline by decrypting Canon's FIR and re-encrypting it
    to a byte-identical result, and confirming its stored checksum recomputes."""
    dec = bytearray(official_enc)
    for n in range(0x20, len(dec)):
        i = n - 0x20
        dec[n] ^= k1[i % len(k1)] ^ k2[i % len(k2)]
    s = sum(b for i, b in enumerate(dec) if i not in (0x20, 0x21, 0x22, 0x23))
    csum_ok = struct.unpack_from("<I", dec, 0x20)[0] == ((~s) & 0xFFFFFFFF)
    re = bytearray(dec)
    for n in range(0x20, len(re)):
        i = n - 0x20
        re[n] ^= k1[i % len(k1)] ^ k2[i % len(k2)]
    return csum_ok, bytes(re) == official_enc

if __name__ == "__main__":
    official = open(sys.argv[1], "rb").read()
    payload  = open(sys.argv[2], "rb").read()
    k1 = open(sys.argv[3], "rb").read()
    k2 = open(sys.argv[4], "rb").read()
    out = sys.argv[5]
    version = (sys.argv[6] if len(sys.argv) > 6 else "1.0.6").encode()
    enc, data_off = build(official, payload, k1, k2, version)
    open(out, "wb").write(enc)
    print("wrote %s  size=%d  data_off=0x%x  modelid=0x%08x  version=%s" %
          (out, len(enc), data_off, struct.unpack_from("<I", enc, 0)[0], version.decode()))
