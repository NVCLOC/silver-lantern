#!/usr/bin/env python3
"""cfw_fir.py -- build the "CFW" display proof-of-concept FIR for the EOS 30D (fw 1.0.6).

Method (see docs/CFW_DISPLAY_POC.md): reuse Canon's own 1.0.6 updater ("flasher"), which
already drives this camera's LCD from the exact context our FIR code runs in. We keep it
byte-exact except the three text lines of its "Error with update file." dialog, and give
it a deliberately invalid data index. The flasher's own checksum check then fails, so it
takes Canon's write-free error path: InitializeGUI -> error dialog (now reading "CFW").
The flash-update message (id 2) is posted only by the confirm dialog's OK handler, which
exists only on the valid-data branch, so nothing is written to flash/NVRAM/bootflag.

Usage: cfw_fir.py <30d00106.fir (Canon, encrypted)> <30d00106 decrypted> <out 30D00107.FIR>

Reads the operator's own Canon files at runtime; no Canon bytes are stored in this repo.
GPLv2. Part of Silver Lantern.
"""
import hashlib, struct, sys

ENC_SHA = "1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722"
DEC_SHA = "2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f"
LOAD = 0x800000          # main firmware loads the whole FIR file here [RE: flasher 0x801638]
KS_PERIOD = 512 * 513    # fw2 XOR tables crypt1[512] ^ crypt2[513]

# Error-dialog draw handler 0x8019F0 copies these three strings (memcpy lengths 0x18/0x16/0xC)
# from literal-pool words at 0x801B98/0x801B9C/0x801BA0. Addresses are flasher RAM addresses.
TEXT = [  # (addr, Canon text, replacement)
    (0x8019B4, b"Error with update file.", b"CFW"),
    (0x8019CC, b"Please check the file", b" "),   # space, not "", to avoid an empty-string draw
    (0x8019E4, b"on CF card.", b" "),
]
POOL = [(0x801B98, 0x8019B4), (0x801B9C, 0x8019CC), (0x801BA0, 0x8019E4)]


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def fsum(b):  # Canon whole-file checksum: ~sum of bytes, skipping the field at 0x20
    return (~(sum(b) - sum(b[0x20:0x24]))) & 0xFFFFFFFF


def load(enc, dec):
    """Verify the pinned Canon inputs; return (header+flasher image as loaded at LOAD, keystream)."""
    if hashlib.sha256(enc).hexdigest() != ENC_SHA or hashlib.sha256(dec).hexdigest() != DEC_SHA:
        sys.exit("refusing: inputs are not Canon's 30D 1.0.6 FIR / its decryption (offsets are pinned)")
    assert u32(dec, 0) == 0x80000234 and u32(dec, 0x20) == fsum(dec), "bad 1.0.6 header"
    ks = bytes(a ^ b for a, b in zip(enc[0x20:], dec[0x20:]))
    assert len(ks) > 2 * KS_PERIOD and ks[:-KS_PERIOD] == ks[KS_PERIOD:], "keystream period mismatch"
    img = bytearray(dec[:u32(dec, 0x28)])
    for pool, target in POOL:
        assert u32(img, pool - LOAD) == target, "dialog literal pool moved"
    return img, ks[:KS_PERIOD]


def build(enc, dec):
    img, ks = load(enc, dec)
    for addr, old, new in TEXT:
        o = addr - LOAD
        assert img[o:o + len(old) + 1] == old + b"\0", "unexpected text at 0x%X" % addr
        img[o:o + len(old)] = new.ljust(len(old), b"\0")
    return finish(img, ks)


def finish(img, ks, tail=b""):
    """Append the failing data index (+ `tail`), set version/checksum, encrypt. -> (out, img, ks)."""
    img = bytearray(img)
    img[0x10:0x20] = b"1.0.7".ljust(16, b"\0")   # > 1.0.6 so the camera offers the update
    # Data index (0x18 B): zero sizes => flasher sums 0x14 zero bytes => ~0 = 0xFFFFFFFF.
    # Stored checksum 0 can never match, forcing Canon's error path. [RE: 0x801624]
    index = bytes(0x18)
    img += index + tail
    struct.pack_into("<I", img, 0x20, fsum(img))

    out = bytearray(img)
    for n in range(0x20, len(out)):
        out[n] ^= ks[(n - 0x20) % KS_PERIOD]
    return bytes(out), bytes(img), ks


def emulate_check(img):
    """Run the flasher's own FIR check (0x801624) on `img` loaded at LOAD; return r0.
    Bit 0 set = Canon's 'invalid FIR' branch (InitializeGUI -> error dialog)."""
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC
    mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
    mu.mem_map(0, 0x100000)                              # flasher .data/.bss + our stack
    size = (len(img) + 0xFFFF) & ~0xFFFF
    mu.mem_map(LOAD, size)
    mu.mem_write(LOAD, bytes(img))
    STOP = 0xF0000
    def hook(uc, addr, sz, _):
        if addr == 0x8CA228:                              # debug printf: skip
            uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
    mu.hook_add(UC_HOOK_CODE, hook, begin=0x8CA228, end=0x8CA228)
    mu.reg_write(UC_ARM_REG_SP, 0xE0000)
    mu.reg_write(UC_ARM_REG_LR, STOP)
    mu.emu_start(0x801624, STOP, count=500_000_000)   # Canon's full data sum is ~60M insns
    assert mu.reg_read(UC_ARM_REG_PC) == STOP, "emulation did not return from 0x801624"
    return mu.reg_read(UC_ARM_REG_R0)


def selfcheck(out, img, dec, ks, allowed=None):
    """`allowed`: RAM address ranges [(lo, hi)] the flasher may differ in (default: dialog text)."""
    back = bytearray(out)
    for n in range(0x20, len(back)):
        back[n] ^= ks[(n - 0x20) % KS_PERIOD]
    assert bytes(back) == img and u32(img, 0x20) == fsum(img) and u32(img, 0) == 0x80000234
    data_off = u32(dec, 0x28)
    assert u32(img, 0x28) == data_off and img[data_off:data_off + 0x18] == bytes(0x18)
    diff = [i for i in range(0x30, data_off) if img[i] != dec[i]]
    if allowed is None:
        allowed = [(a, a + len(old)) for a, old, _ in TEXT]
    ok = set()
    for lo, hi in allowed:
        ok |= set(range(lo - LOAD, hi - LOAD))
    assert diff and set(diff) <= ok, "flasher changed outside the allowed ranges"
    assert emulate_check(dec) & 1 == 0, "control failed: Canon's own FIR should pass its check"
    assert emulate_check(img) & 1 == 1, "CFW FIR would NOT take the error (dialog) path"
    return len(diff)


if __name__ == "__main__":
    if len(sys.argv) != 4:
        sys.exit(__doc__)
    enc, dec = (open(p, "rb").read() for p in sys.argv[1:3])
    out, img, ks = build(enc, dec)
    n = selfcheck(out, img, dec, ks)
    open(sys.argv[3], "wb").write(out)
    print("wrote %s  %d B  sha256 %s" % (sys.argv[3], len(out), hashlib.sha256(out).hexdigest()))
    print("self-check OK: header/checksum/round-trip; %d flasher bytes changed (dialog text only);"
          " emulated 0x801624: Canon FIR -> valid, CFW FIR -> error dialog path" % n)
