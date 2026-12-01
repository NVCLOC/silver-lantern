#!/usr/bin/env python3
"""memory_map_check.py -- normal-operation memory boundaries of the EOS 30D (1.0.6).

Re-derives, from Canon's MAIN_FIRMWARE on every run, the memory map a resident Silver
Lantern application has to respect, and checks runtime/sl_30d_memmap.h against it:

  M1 pool     usrInit calls kernelInit(usrRoot 0xFF810A10, stack 0x4000, pool 0x2CE70,
              sysMemTop()); sysMemTop() is 0x180000 for the booted configuration
              (word 0x1994 = 0, so the 128 MB default and the -0x7E80000 cap apply).
  M2 bss      usrInit zeroes [0xEEF0, 0x2CE70): the RAM image's .bss, ending exactly at
              the pool start.
  M3 app bufs the app-init call at 0xFF811158 is given 0x180000 and 0x1C0000 with a
              0x40000 size: two 256 KiB buffers, [0x180000,0x200000).
  M4 heap     0xFF8112E4 creates the application heap with base 0x200000 and end
              0x800000; 0xFFB17E84 turns that into size 0x600000 and calls 0xFFB18174,
              storing the heap id at 0xDFA8.
  M5 alloc    alloc 0xFFB17F1C -> 0xFFB18524, free 0xFFB17F38 -> 0xFFB186AC,
              realloc 0xFFB17EF8 -> 0xFFB182E8; free asserts (../Memory/Memory.c) on a
              misaligned or foreign block instead of returning an error.
  M6 memory   AllocateMemory 0xFFB1E6B0 allocates from that heap and logs the size.
  M7 subheap  Canon carves sub-heaps out of it: FileCache allocates 0x25800 and 0x15400
              via AllocateMemory and initialises a partition in each.
  M8 in use   the heap is live from init: 353 call sites allocate from it directly,
              278 call AllocateMemory, 10 sites create partitions, 704 sites free.
  M9 header   runtime/sl_30d_memmap.h agrees with M1-M8 and the regions are contiguous
              from 0x1900 to 0x800000: no gap is left unattributed.

Above 0x00800000 nothing is attributed: the FIR load address belongs to the bootloader
path, not to normal operation. No region is reported as free.

Every fact has a negative control: a one-word mutation that must make it fail. Exit status
is non-zero when a fact fails or a control is accepted.

Usage: python3 tools/memory_map_check.py [item1_MAIN_FIRMWARE.bin] [runtime/sl_30d_memmap.h]
Needs capstone 5.x. GPLv2. Part of Silver Lantern.
"""
import os
import re
import struct
import sys

from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM

ROM = 0xFF810000
DATA_SRC, DATA_DST, DATA_LEN = 0xFFB58FD0, 0x1900, 0xD5F0
BSS_START, POOL_START = 0xEEF0, 0x2CE70
KERNEL_INIT = 0xFFB3B104
BZERO_TAIL = 0xFFB2CD88
HEAP_CREATE, HEAP_INIT = 0xFFB17E84, 0xFFB18174
ALLOC, FREE, REALLOC = 0xFFB17F1C, 0xFFB17F38, 0xFFB17EF8
CORE_ALLOC, CORE_FREE = 0xFFB18524, 0xFFB186AC
ALLOC_MEMORY = 0xFFB1E6B0
HEAP_ID, MEMSIZE, MEMTOP = 0xDFA8, 0x1994, 0x1998
# M8 call-site counts in 1.0.6; the negative control moves one of them.
N_ALLOC, N_ALLOC_MEMORY, N_INIT, N_FREE = 353, 278, 10, 704
# Mutation targets for M8's first call site are found at run time.

md = Cs(CS_ARCH_ARM, CS_MODE_ARM)


def u32(img, a):
    return struct.unpack_from("<I", img, a - ROM)[0]


def ins(img, a):
    i = next(md.disasm(img[a - ROM:a - ROM + 4], a), None)
    return (i.mnemonic + " " + i.op_str) if i else "?"


def bl_target(img, a):
    w = u32(img, a)
    if (w & 0x0E000000) != 0x0A000000:
        return None
    off = w & 0xFFFFFF
    off -= 0x1000000 if off & 0x800000 else 0
    return a + 8 + off * 4


def b_target(img, a):
    w = u32(img, a)
    if (w & 0x0F000000) != 0x0A000000:
        return None
    off = w & 0xFFFFFF
    off -= 0x1000000 if off & 0x800000 else 0
    return a + 8 + off * 4


def lit(img, a):
    """Literal loaded by `ldr Rd, [pc, #imm]` at address a."""
    i = next(md.disasm(img[a - ROM:a - ROM + 4], a), None)
    if i is None or i.mnemonic != "ldr" or "[pc," not in i.op_str:
        return None
    imm = int(i.op_str.split("#")[1].rstrip("]"), 0)
    return u32(img, a + 8 + imm)


def cstr(img, a):
    if not ROM <= a < ROM + len(img):
        return None
    o = a - ROM
    e = img.find(b"\0", o, o + 64)
    return img[o:e].decode("latin1") if e > o else None


def bl_refs(img, target):
    out = []
    for o in range(0, len(img) - 3, 4):
        w = struct.unpack_from("<I", img, o)[0]
        if (w & 0x0E000000) != 0x0A000000:
            continue
        off = w & 0xFFFFFF
        off -= 0x1000000 if off & 0x800000 else 0
        if ROM + o + 8 + off * 4 == target:
            out.append(ROM + o)
    return out


def derive(img):
    """Return the map derived from the image alone, as a dict of ints."""
    m = {}
    m["pool_start"] = lit(img, 0xFF810B78)                     # r5 = pool start
    m["kernel_entry"] = lit(img, 0xFF810C18)                   # r0 = usrRoot
    m["stack"] = int(ins(img, 0xFF810C1C).split("#")[1], 0)    # mov r1, #0x4000
    m["bss_start"] = lit(img, 0xFF810B80)                      # r0 = bss start
    m["buf0"] = int(ins(img, 0xFF81114C).split("#")[1], 0)     # mov r2, #0x180000
    m["buf1"] = int(ins(img, 0xFF811140).split("#")[1], 0)     # mov ip, #0x1c0000
    m["buf_size"] = int(ins(img, 0xFF811144).split("#")[1], 0)  # mov r3, #0x40000
    m["heap_start"] = int(ins(img, 0xFF8112EC).split("#")[1], 0)
    m["heap_end"] = int(ins(img, 0xFF8112E8).split("#")[1], 0)
    # sysMemTop(): 0x1994 is zero in the booted .data, so 128 MB default, then
    # + 0xF8000000 + 0x180000 (mod 2^32), which is memsize - 0x7E80000.
    memsize = u32(img, DATA_SRC + (MEMSIZE - DATA_DST))
    default = int(ins(img, 0xFF8103BC).split("#")[1], 0)       # moveq r3, #0x8000000
    a1 = int(ins(img, 0xFF8103C8).split("#")[1], 0)            # add r3, r3, #0xf8000000
    a2 = int(ins(img, 0xFF8103CC).split("#")[1], 0)            # add r3, r3, #0x180000
    m["memsize_word"] = memsize
    m["sys_top"] = (((memsize or default) + a1 + a2) & 0xFFFFFFFF)
    m["data_len"] = DATA_LEN
    return m


# ------------------------------------------------------------------ facts
def m1_pool(img):
    bad = []
    want = {0xFF810B78: "ldr r5, [pc, #0xb8]", 0xFF810C14: "mov r2, r5",
            0xFF810C1C: "mov r1, #0x4000", 0xFF810C28: "bl #0xffb3b104",
            0xFF8103A0: "ldr r1, [pc, #0x38]", 0xFF8103AC: "ldr r2, [pc, #0x30]",
            0xFF8103B4: "ldr r3, [r2]", 0xFF8103BC: "moveq r3, #0x8000000",
            0xFF8103C8: "add r3, r3, #0xf8000000", 0xFF8103CC: "add r3, r3, #0x180000"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if bl_target(img, 0xFF810C28) != KERNEL_INIT:
        bad.append("kernelInit call target %r" % bl_target(img, 0xFF810C28))
    if lit(img, 0xFF8103A0) != MEMTOP or lit(img, 0xFF8103AC) != MEMSIZE:
        bad.append("sysMemTop cache word %#x, memsize word %#x" %
                   (lit(img, 0xFF8103A0) or 0, lit(img, 0xFF8103AC) or 0))
    m = derive(img)
    if m["kernel_entry"] != 0xFF810A10:
        bad.append("usrRoot %#x" % m["kernel_entry"])
    if m["pool_start"] != POOL_START:
        bad.append("pool start %#x, want %#x" % (m["pool_start"], POOL_START))
    if m["sys_top"] <= m["pool_start"]:
        bad.append("pool end %#x not above its start %#x" % (m["sys_top"], m["pool_start"]))
    if m["memsize_word"] != 0:
        bad.append("boot .data word 0x%X = %#x, not 0 (the default path is what boots)" %
                   (MEMSIZE, m["memsize_word"]))
    if m["sys_top"] != 0x180000:
        bad.append("sysMemTop() = %#x, want 0x180000" % m["sys_top"])
    if u32(img, DATA_SRC + (MEMTOP - DATA_DST)) != 0:
        bad.append("cached sysMemTop word 0x%X is preset" % MEMTOP)
    return bad, "kernelInit(usrRoot, 0x4000, %#x, sysMemTop=%#x)" % (m["pool_start"], m["sys_top"])


def m2_bss(img):
    bad = []
    want = {0xFF810B80: "ldr r0, [pc, #0xb4]", 0xFF810B84: "rsb r1, r0, r5",
            0xFF810B88: "bl #0xffb3e6b8", 0xFFB3E6B8: "mov r2, #0",
            0xFFB3E6C4: "b #0xffb2cd88"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    m = derive(img)
    if m["bss_start"] != BSS_START:
        bad.append("bss start %#x, want %#x" % (m["bss_start"], BSS_START))
    if m["pool_start"] != POOL_START:
        bad.append("pool start %#x" % m["pool_start"])
    if b_target(img, 0xFFB3E6C4) != BZERO_TAIL:
        bad.append("bzero tail %r" % b_target(img, 0xFFB3E6C4))
    return bad, "bzero([%#x, %#x)) = .bss, ends at the pool start" % (m["bss_start"], m["pool_start"])


def m3_app_buffers(img):
    bad = []
    want = {0xFF811140: "mov ip, #0x1c0000", 0xFF811144: "mov r3, #0x40000",
            0xFF81114C: "mov r2, #0x180000", 0xFF811158: "bl #0xffb1f238"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    m = derive(img)
    if m["buf1"] != m["buf0"] + m["buf_size"]:
        bad.append("buffers not adjacent: %#x + %#x != %#x" % (m["buf0"], m["buf_size"], m["buf1"]))
    if m["buf1"] + m["buf_size"] != m["heap_start"]:
        bad.append("buffer 1 ends at %#x, heap starts at %#x" %
                   (m["buf1"] + m["buf_size"], m["heap_start"]))
    return bad, "[%#x, %#x) and [%#x, %#x) given to 0xFFB1F238" % (
        m["buf0"], m["buf1"], m["buf1"], m["buf1"] + m["buf_size"])


def m4_heap(img):
    bad = []
    want = {0xFF8112E8: "mov r1, #0x800000", 0xFF8112EC: "mov r0, #0x200000",
            0xFF8112F4: "bl #0xffb17e84", 0xFFB17E88: "ldr r4, [pc, #0x34]",
            0xFFB17E98: "rsb r1, r3, r1", 0xFFB17EA0: "bl #0xffb18174",
            0xFFB17EB0: "str r3, [r4]"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    m = derive(img)
    if m["heap_end"] - m["heap_start"] != 0x600000:
        bad.append("heap size %#x, want 0x600000" % (m["heap_end"] - m["heap_start"]))
    if lit(img, 0xFFB17E88) != HEAP_ID:
        bad.append("heap id word %#x" % (lit(img, 0xFFB17E88) or 0))
    if bl_target(img, 0xFFB17EA0) != HEAP_INIT:
        bad.append("partition initialiser target %r" % bl_target(img, 0xFFB17EA0))
    return bad, "heap [%#x, %#x) = %#x bytes, id at %#x" % (
        m["heap_start"], m["heap_end"], m["heap_end"] - m["heap_start"], HEAP_ID)


def m5_allocator(img):
    bad = []
    seq = {0xFFB17F1C: "str lr, [sp, #-4]!", 0xFFB17F30: "b #0xffb18524",
           0xFFB17F38: "str lr, [sp, #-4]!", 0xFFB17F4C: "b #0xffb186ac",
           0xFFB17EF8: "str lr, [sp, #-4]!", 0xFFB17F14: "b #0xffb182e8",
           0xFFB18174: "mov ip, r0", 0xFFB18588: "add r7, r3, #0xc",
           0xFFB186BC: "tst r7, #3", 0xFFB186E0: "ldr r1, [pc, #0x16c]"}
    for a, t in seq.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if (b_target(img, 0xFFB17F30), b_target(img, 0xFFB17F4C), b_target(img, 0xFFB17F14)) != \
            (CORE_ALLOC, CORE_FREE, 0xFFB182E8):
        bad.append("tail branches %r %r %r" % (b_target(img, 0xFFB17F30),
                                              b_target(img, 0xFFB17F4C), b_target(img, 0xFFB17F14)))
    if cstr(img, lit(img, 0xFFB186E0) or 0) != "../Memory/Memory.c":
        bad.append("free's assert file %r" % cstr(img, lit(img, 0xFFB186E0) or 0))
    if not any(cstr(img, a) and cstr(img, a).startswith("memPartAlloc") for a in find_all(img, b"memPartAlloc")):
        bad.append("VxWorks memPartLib string missing (second allocator family)")
    return bad, "alloc/free/realloc over one heap; free asserts on a foreign or misaligned block"


def find_all(img, needle):
    out, i = [], 0
    while True:
        i = img.find(needle, i)
        if i < 0:
            return out
        out.append(ROM + i)
        i += 1


def m6_allocate_memory(img):
    bad = []
    want = {0xFFB1E6B0: "push {r4, r5, lr}", 0xFFB1E6C8: "bl #0xffb17f1c"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if bl_target(img, 0xFFB1E6C8) != ALLOC:
        bad.append("AllocateMemory's allocation target %r" % bl_target(img, 0xFFB1E6C8))
    names = find_all(img, b"AllocateMemory")
    if not names:
        bad.append("AllocateMemory name missing")
    # The logged name is held in the function's own literal pool.
    near = [a for a in names
            if any(0xFFB1E6B0 <= p < 0xFFB1E710 and u32(img, p) == a for p in range(0xFFB1E6B0, 0xFFB1E710, 4))]
    if not near:
        bad.append("AllocateMemory name is not used by 0xFFB1E6B0")
    return bad, "AllocateMemory 0xFFB1E6B0 -> 0xFFB17F1C (logged)"


def m7_sub_heaps(img):
    bad = []
    want = {0xFF940250: "mov r0, #0x25800", 0xFF940254: "bl #0xffb1e6b0",
            0xFF940258: "mov r1, #0x25800", 0xFF94025C: "bl #0xffb18174",
            0xFF940280: "mov r0, #0x15400", 0xFF940288: "mov r1, #0x15400",
            0xFF94028C: "bl #0xffb18174"}
    for a, t in want.items():
        if ins(img, a) != t:
            bad.append("%08x: %s, want %s" % (a, ins(img, a), t))
    if bl_target(img, 0xFF940254) != ALLOC_MEMORY or bl_target(img, 0xFF94025C) != HEAP_INIT:
        bad.append("FileCache sub-heap chain")
    return bad, "sub-heaps 0x25800 and 0x15400 carved from AllocateMemory"


def m8_in_use(img):
    bad = []
    counts = {"alloc": len(bl_refs(img, ALLOC)), "AllocateMemory": len(bl_refs(img, ALLOC_MEMORY)),
              "init": len(bl_refs(img, HEAP_INIT)), "free": len(bl_refs(img, FREE))}
    want = {"alloc": N_ALLOC, "AllocateMemory": N_ALLOC_MEMORY, "init": N_INIT, "free": N_FREE}
    for k in want:
        if counts[k] != want[k]:
            bad.append("%s call sites %d, want %d" % (k, counts[k], want[k]))
    return bad, "alloc %d, AllocateMemory %d, init %d, free %d call sites" % (
        counts["alloc"], counts["AllocateMemory"], counts["init"], counts["free"])


def header_consts(text):
    return {k: int(v, 0) for k, v in re.findall(r"#define\s+(SL_MM_\w+)\s+\(?(0x[0-9A-Fa-f]+|\d+)", text)}


def m9_header(img, header):
    bad = []
    m = derive(img)
    c = header_consts(header)
    want = {
        "SL_MM_IMAGE_DATA_START": DATA_DST,
        "SL_MM_IMAGE_DATA_END": m["bss_start"],
        "SL_MM_IMAGE_BSS_START": m["bss_start"],
        "SL_MM_IMAGE_BSS_END": m["pool_start"],
        "SL_MM_SYS_POOL_START": m["pool_start"],
        "SL_MM_SYS_POOL_END": m["sys_top"],
        "SL_MM_APP_BUF0_START": m["buf0"],
        "SL_MM_APP_BUF0_END": m["buf1"],
        "SL_MM_APP_BUF1_START": m["buf1"],
        "SL_MM_APP_BUF1_END": m["buf1"] + m["buf_size"],
        "SL_MM_APP_HEAP_START": m["heap_start"],
        "SL_MM_APP_HEAP_END": m["heap_end"],
        "SL_MM_APP_HEAP_ID_ADDR": HEAP_ID,
        "SL_MM_FN_HEAP_CREATE": HEAP_CREATE,
        "SL_MM_FN_HEAP_INIT": HEAP_INIT,
        "SL_MM_FN_ALLOC": ALLOC,
        "SL_MM_FN_FREE": FREE,
        "SL_MM_FN_REALLOC": REALLOC,
        "SL_MM_FN_ALLOC_MEMORY": ALLOC_MEMORY,
        "SL_MM_FN_CORE_ALLOC": CORE_ALLOC,
        "SL_MM_FN_CORE_FREE": CORE_FREE,
    }
    for k, v in want.items():
        if c.get(k) != v:
            bad.append("%s = %r, image %#x" % (k, c.get(k), v))
    # Contiguous coverage, no gap presented as spare.
    order = ["SL_MM_IMAGE_DATA_START", "SL_MM_IMAGE_DATA_END", "SL_MM_IMAGE_BSS_START",
             "SL_MM_IMAGE_BSS_END", "SL_MM_SYS_POOL_START", "SL_MM_SYS_POOL_END",
             "SL_MM_APP_BUF0_START", "SL_MM_APP_BUF0_END", "SL_MM_APP_BUF1_START",
             "SL_MM_APP_BUF1_END", "SL_MM_APP_HEAP_START", "SL_MM_APP_HEAP_END"]
    vals = [c.get(k) for k in order]
    for i in range(0, len(vals) - 1, 2):
        if vals[i] is None or vals[i + 1] is None or vals[i] >= vals[i + 1]:
            bad.append("region %s..%s empty or missing" % (order[i], order[i + 1]))
        elif i + 2 < len(vals) and vals[i + 1] != vals[i + 2]:
            bad.append("gap between %s and %s: %#x != %#x" % (order[i + 1], order[i + 2],
                                                              vals[i + 1], vals[i + 2]))
    if c.get("SL_MM_APP_HEAP_END") != 0x800000:
        bad.append("heap top %r is not the end of the attributed map" % c.get("SL_MM_APP_HEAP_END"))
    return bad, "header matches the image; 0x1900..0x800000 covered with no spare range"


FACTS = [("M1", m1_pool), ("M2", m2_bss), ("M3", m3_app_buffers), ("M4", m4_heap),
         ("M5", m5_allocator), ("M6", m6_allocate_memory), ("M7", m7_sub_heaps),
         ("M8", m8_in_use)]
HEADER_FACT = ("M9", m9_header)


def patch(img, a, fn):
    b = bytearray(img)
    struct.pack_into("<I", b, a - ROM, fn(u32(img, a)) & 0xFFFFFFFF)
    return bytes(b)


CONTROLS = [
    ("M1", "pool start literal +4", 0xFF810B78 + 8 + 0xB8, lambda w: w + 4),
    ("M1", "128 MB default +4", 0xFF8103BC, lambda w: w + 4),
    ("M1", "boot .data memsize word nonzero", DATA_SRC + (MEMSIZE - DATA_DST), lambda w: 1),
    ("M2", ".bss start literal +4", 0xFF810B80 + 8 + 0xB4, lambda w: w + 4),
    ("M3", "app buffer size +4", 0xFF811144, lambda w: w + 4),
    ("M3", "app buffer 1 base +4", 0xFF811140, lambda w: w + 4),
    ("M4", "heap end +4", 0xFF8112E8, lambda w: w + 4),
    ("M4", "partition initialiser retargeted", 0xFFB17EA0, lambda w: w + 1),
    ("M5", "alloc tail retargeted", 0xFFB17F30, lambda w: w + 1),
    ("M5", "free alignment test 3 -> 7", 0xFFB186BC, lambda w: (w & ~0xFFF) | 7),
    ("M5", "free assert file literal moved", 0xFFB186E0, lambda w: w + 4),
    ("M6", "AllocateMemory retargeted", 0xFFB1E6C8, lambda w: w + 1),
    ("M7", "FileCache sub-heap size +4", 0xFF940258, lambda w: w + 4),
    ("M8", "one alloc call site retargeted", None, lambda w: w + 1),
]
HEADER_CONTROLS = [
    ("heap end 0x800000 -> 0x800004", lambda t: re.sub(r"(#define\s+SL_MM_APP_HEAP_END\s+)0x[0-9A-Fa-f]+", r"\g<1>0x00800004", t)),
    ("pool end 0x180000 -> 0x17F000", lambda t: re.sub(r"(#define\s+SL_MM_SYS_POOL_END\s+)0x[0-9A-Fa-f]+", r"\g<1>0x0017F000", t)),
    ("free entry -> alloc entry", lambda t: re.sub(r"(#define\s+SL_MM_FN_FREE\s+)0x[0-9A-Fa-f]+", r"\g<1>0xFFB17F1C", t)),
]


def main():
    here = os.path.dirname(os.path.abspath(__file__))
    rom_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
        here, "..", "artifacts", "recovered_scratchpad", "fw_dl", "30d106", "item1_MAIN_FIRMWARE.bin")
    hdr_path = sys.argv[2] if len(sys.argv) > 2 else os.path.join(here, "..", "runtime", "sl_30d_memmap.h")
    if not os.path.exists(rom_path):
        print("SKIP: MAIN_FIRMWARE.bin not present (git-ignored)")
        return 0
    img = open(rom_path, "rb").read()
    header = open(hdr_path).read()
    fails = 0
    for name, fn in FACTS:
        bad, note = fn(img)
        print("%-3s %s  %s" % (name, "ok  " if not bad else "FAIL", note))
        for b in bad:
            print("      " + b)
        fails += bool(bad)
    bad, note = m9_header(img, header)
    print("%-3s %s  %s" % (HEADER_FACT[0], "ok  " if not bad else "FAIL", note))
    for b in bad:
        print("      " + b)
    fails += bool(bad)

    # Substitute the first allocation call site for the M8 control.
    first_alloc = bl_refs(img, ALLOC)[0]
    controls = [(f, w, first_alloc if a is None else a, fn) for f, w, a, fn in CONTROLS]
    facts = dict(FACTS)
    rejected = 0
    for fact, what, a, fn in controls:
        bad, _ = facts[fact](patch(img, a, fn))
        print("ctl %-3s %s  %s" % (fact, "rejected" if bad else "ACCEPTED", what))
        rejected += bool(bad)
    for what, fn in HEADER_CONTROLS:
        mutated = fn(header)
        bad, _ = m9_header(img, mutated) if mutated != header else (["sub did not apply"], "")
        ok = bool(bad) and mutated != header
        print("ctl M9  %s  %s" % ("rejected" if ok else "ACCEPTED", what))
        rejected += ok
    total = len(controls) + len(HEADER_CONTROLS)
    ok = fails == 0 and rejected == total
    print("RESULT: %s (%d/%d facts, %d/%d controls rejected)" %
          ("PASS" if ok else "FAIL", len(FACTS) + 1 - fails, len(FACTS) + 1, rejected, total))
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
