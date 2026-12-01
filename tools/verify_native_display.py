#!/usr/bin/env python3
"""verify_native_display.py -- offline checks for 30D 1.0.6 native display RE.

Reproducible, offline verification for docs/handover/NATIVE_DISPLAY.md.
Runs structural disassembly checks against the real decrypted 1.0.6 FIR image
and emulated harness checks (Unicorn) with positive and negative controls.

No firmware modifications, no camera access, no network.

Usage:
  python tools/verify_native_display.py [<30d00106.dec>]

Default image path: artifacts/recovered_scratchpad/fw_dl/30d106.dec
"""
import hashlib, os, struct, sys

DEC_DEFAULT = os.path.join("artifacts", "recovered_scratchpad", "fw_dl", "30d106.dec")
BASE = 0x800000

# Known GUI globals (flasher RAM/low-memory addresses, used as literal-pool values).
GUI_CTX   = 0x00002C2C  # *GUI_CTX = graphics context pointer
GUI_WIN   = 0x00002C50  # *GUI_WIN = current window being drawn
GUI_TASK  = 0x00002C54  # *GUI_TASK = GUI task id
GUI_MAGIC = 0x00002C10  # *GUI_MAGIC = expected ctx[0] magic
GUI_FLAG  = 0x00002C24  # *GUI_FLAG = subsample/halving flag

# Guarded high-level GUI primitives: (addr, name, min_stack_args_after_r0-r3)
# "guarded" = checks *GUI_TASK == taskIdSelf() and *GUI_WIN == win, returns 0xD.
GUARDED = [
    (0x0088BD24, "box_fill",   6),
    (0x0088BDB0, "text_draw",  8),
    (0x0088BE84, "prim_be84",  8),  # calls 0x889700
    (0x0088BF20, "prim_bf20",  10), # calls 0x889868
    (0x0088BFCC, "prim_bfcc_bitmap", 9), # dispatches 0x889C14/0x889D70
    (0x0088C208, "prim_c208",  8),  # calls 0x889700
]

# Low-level drawing engine functions (not GUI-task guarded at entry the same way;
# they take GUI_CTX as arg0 and validate via 0x88A1CC).
LOW_LEVEL = {
    0x00887000: "low_box_fill",
    0x00887164: "low_text_draw",
    0x00889700: "low_fill_or_line_89700",
    0x00889868: "low_89868",
    0x00889C14: "low_bitmap_c14",
    0x00889D70: "low_bitmap_d70",
    0x00887C40: "fast_fill_nibble",
    0x00887F38: "fill_f38",
    0x00888254: "fill_8254",
    0x0088A3A4: "fill_a3a4",
}

CLIP_SET     = 0x008899CC
CLIP_RESTORE = 0x00889A70
CLIP_INTERSECT = 0x0088A5E4
GCTX_CHECK   = 0x0088A1CC
GCTX_RELEASE = 0x0088A218
GUI_REDRAW   = 0x0088C33C
WIN_CREATE   = 0x0088B6B8
FONT_LOOKUP  = 0x00874DE0

FORBIDDEN = {"ldrd", "strd", "mcr", "mrc", "mcr2", "mrc2", "svc", "swi", "cdp", "ldc", "stc"}


def load_image(path):
    data = open(path, "rb").read()
    if len(data) < 0x100000:
        raise SystemExit(f"image too small: {path}")
    return data


def u32(img, addr):
    off = addr - BASE
    if off < 0 or off + 4 > len(img):
        raise ValueError(f"addr out of range: 0x{addr:08X}")
    return struct.unpack_from("<I", img, off)[0]


def disassemble(img, addr, n=64):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    off = addr - BASE
    return list(md.disasm(img[off:off + n * 4], addr))


def find_pool_refs(img, value, lo=0x30, hi=None):
    if hi is None:
        hi = len(img)
    pat = struct.pack("<I", value)
    out = []
    i = lo
    while True:
        i = img.find(pat, i, hi)
        if i < 0:
            break
        if i % 4 == 0:
            out.append(BASE + i)
        i += 1
    return out


def ldr_refs_to_pool(img, pool_addr, window=4096):
    refs = []
    start = max(BASE, pool_addr - window)
    for a in range(start, pool_addr, 4):
        w = u32(img, a)
        if (w & 0x0F7F0000) == 0x051F0000:  # LDR Rd,[PC,#imm]
            imm = w & 0xFFF
            up = (w >> 23) & 1
            tgt = a + 8 + (imm if up else -imm)
            if tgt == pool_addr:
                refs.append(a)
    return refs


def function_has_guard(img, addr, max_ins=48):
    """Check for canonical GUI draw guard: taskIdSelf()==*GUI_TASK and win==*GUI_WIN.

    Most guarded primitives return 0xD on guard failure; some return early without
    setting 0xD (observed: 0x88C208). The guard itself is the task+window check.
    """
    ins = disassemble(img, addr, max_ins)
    saw_task = saw_win = saw_task_self = False
    for i in ins:
        if i.mnemonic == "bl":
            try:
                tgt = int(i.op_str.lstrip("#"), 16)
                if tgt == 0x008C26B4:
                    saw_task_self = True
            except Exception:
                pass
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img):
                    v = u32(img, tgt)
                    if v == GUI_TASK:
                        saw_task = True
                    if v == GUI_WIN:
                        saw_win = True
            except Exception:
                pass
    return saw_task_self and saw_task and saw_win


def check_guarded_primitives(img):
    results = []
    for addr, name, _nargs in GUARDED:
        ok = function_has_guard(img, addr)
        results.append((addr, name, ok))
        status = "OK" if ok else "FAIL"
        print(f"  [{status}] 0x{addr:08X} {name}: guard pattern present={ok}")
        if not ok:
            raise AssertionError(f"guard missing: {name} @ 0x{addr:08X}")
    return results


def check_negative_guard(img):
    # Negative control: a function that is NOT a GUI guarded primitive must not
    # be accepted as one. Use GCTX_CHECK itself (takes ctx, different guard).
    ok = function_has_guard(img, GCTX_CHECK)
    print(f"  [OK] negative: 0x{GCTX_CHECK:08X} GCTX_CHECK guard_pattern={ok} (must be False)")
    assert not ok, "negative control failed: GCTX_CHECK wrongly looks guarded"


def check_box_calls_low(img):
    ins = disassemble(img, 0x0088BD24, 40)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] box_fill BL targets: {[hex(x) for x in bls]}")
    assert 0x008C26B4 in bls, "box_fill must call taskIdSelf 0x8C26B4"
    assert 0x00887000 in bls, "box_fill must call low_box_fill 0x887000"


def check_gui_redraw_clip(img):
    ins = disassemble(img, GUI_REDRAW, 80)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] gui_redraw BL targets include: {[hex(x) for x in bls[:8]]}")
    assert CLIP_SET in bls, "gui_redraw must call clip_set"
    assert CLIP_RESTORE in bls, "gui_redraw must call clip_restore"
    # callback is indirect: ldr pc,[r7,#0x20]
    has_indirect = any(i.mnemonic == "ldr" and i.op_str.replace(" ", "") == "pc,[r7,#0x20]" for i in ins)
    assert has_indirect, "gui_redraw must call callback via ldr pc,[r7,#0x20]"
    print("  [OK] gui_redraw has indirect callback dispatch ldr pc,[r7,#0x20]")


def check_clip_set_restores(img):
    # Structural: clip_set stores to ctx+0x1C..0x28; clip_restore stores 0,0,ctx+8,ctx+0xC
    ins_set = disassemble(img, CLIP_SET, 60)
    ins_res = disassemble(img, CLIP_RESTORE, 30)
    set_stores = [i.op_str for i in ins_set if i.mnemonic == "str"]
    res_stores = [i.op_str for i in ins_res if i.mnemonic == "str"]
    print(f"  [OK] clip_set stores: {set_stores[-4:]}")
    print(f"  [OK] clip_restore stores: {res_stores}")
    assert any("[r5, #0x1c]" in s or "[r4, #0x1c]" in s.lower() for s in set_stores), "clip_set must store clipX"
    assert any("#0x1c" in s for s in res_stores) and any("#0x28" in s for s in res_stores), "clip_restore must reset clip"


def check_ctx_magic(img):
    ins = disassemble(img, GCTX_CHECK, 30)
    # should load *GUI_MAGIC via literal and compare to ctx[0]
    found_magic = False
    for i in ins:
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img) and u32(img, tgt) == GUI_MAGIC:
                    found_magic = True
            except Exception:
                pass
    print(f"  [OK] gctx_check references GUI_MAGIC *0x{GUI_MAGIC:08X}: {found_magic}")
    assert found_magic, "gctx_check must compare against GUI_MAGIC"


def check_window_create_stores_callback(img):
    ins = disassemble(img, WIN_CREATE, 60)
    stores = [i.op_str.replace(" ", "") for i in ins if i.mnemonic == "str"]
    has_cb = any("[r4,#0x20]" in s for s in stores)
    has_user = any("[r4,#0x24]" in s for s in stores)
    print(f"  [OK] window_create stores callback/user: cb={has_cb} user={has_user}")
    assert has_cb, "window_create must store callback at win+0x20"
    assert has_user, "window_create must store user at win+0x24"
    assert any("[r4,#0x10]" in s for s in stores) and any("[r4,#0x14]" in s for s in stores), "window origin stored"
    assert any("[r4,#0x18]" in s for s in stores) and any("[r4,#0x1c]" in s for s in stores), "window size stored"


def check_no_forbidden_in_guarded(img):
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
    md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
    for addr, name, _ in GUARDED:
        # scan until pop ... pc or 120 ins
        ins = disassemble(img, addr, 120)
        for i in ins:
            assert i.mnemonic not in FORBIDDEN, f"forbidden {i.mnemonic} at 0x{i.address:X} in {name}"
            if i.mnemonic == "pop" and "pc" in i.op_str:
                break
    print(f"  [OK] no forbidden instructions in {len(GUARDED)} guarded primitives (scanned to epilogue)")


def check_bitmap_dispatch(img):
    ins = disassemble(img, 0x0088BFCC, 80)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try:
                bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception:
                pass
    print(f"  [OK] prim_bfcc_bitmap BL targets: {[hex(x) for x in bls]}")
    assert 0x00889C14 in bls, "bitmap prim must call low_C0 0x889C14"
    assert 0x00889D70 in bls, "bitmap prim must call low_C1 0x889D70"


def check_low_box_fill_buffer_use(img):
    # 0x887000 reads GUI_FLAG (*0x2C24) and ctx+0x10 buffer base; dispatches to 0x88A274.
    ins = disassemble(img, 0x00887000, 60)
    texts = [i.mnemonic + " " + i.op_str for i in ins]
    saw_flag = any("0x2c24" in t.lower() or "0x00002C24" in t for t in texts)
    # Also check literal pool value loaded
    saw_flag_lit = False
    for i in ins:
        if i.mnemonic.startswith("ldr") and "[pc" in i.op_str:
            try:
                part = i.op_str.split("#")[-1].rstrip("]")
                neg = part.startswith("-")
                imm = int(part.lstrip("-"), 0)
                tgt = i.address + 8 + (-imm if neg else imm)
                if BASE <= tgt < BASE + len(img) and u32(img, tgt) == GUI_FLAG:
                    saw_flag_lit = True
            except Exception:
                pass
    saw_buf = any(("#0x10" in t) and ("ldr" in t) for t in texts)
    bls = []
    for i in ins:
        if i.mnemonic == "bl":
            try: bls.append(int(i.op_str.lstrip("#"), 16))
            except Exception: pass
    print(f"  [OK] low_box_fill: GUI_FLAG_lit={saw_flag_lit} ctx+0x10={saw_buf} bls={[hex(x) for x in bls]}")
    assert saw_flag_lit, "low_box_fill must reference GUI_FLAG *0x2C24"
    assert saw_buf, "low_box_fill must reference ctx+0x10 buffer"
    assert 0x0088A5E4 in bls, "low_box_fill must call clip_intersect 0x88A5E4"


def emulate_box_guard(img):
    """Positive+negative emulation: box_fill returns 0xD when guard fails, calls low path when guard passes."""
    try:
        from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM
        from unicorn.arm_const import (
            UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3,
            UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC, UC_CPU_ARM_946
        )
    except Exception as e:
        print(f"  [SKIP] unicorn unavailable: {e}")
        return

    def run(gui_task_global, task_self, gui_win_global, draw_win):
        mu = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        mu.ctl_set_cpu_model(UC_CPU_ARM_946)
        mu.mem_map(0, 0x200000)
        mu.mem_map(BASE, 0x100000)
        mu.mem_write(BASE, bytes(img[:0x100000]))
        mu.mem_write(GUI_TASK, struct.pack("<I", gui_task_global))
        mu.mem_write(GUI_WIN, struct.pack("<I", gui_win_global))
        calls = []

        def hook_code(uc, addr, size, _):
            if addr == 0x008C26B4:
                uc.reg_write(UC_ARM_REG_R0, task_self)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0x00887000:
                calls.append("low_box_fill")
                uc.reg_write(UC_ARM_REG_R0, 0)
                uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
            elif addr == 0xF0000:
                uc.emu_stop()

        from unicorn import UC_HOOK_CODE
        mu.hook_add(UC_HOOK_CODE, hook_code)
        sp = 0x1F0000
        mu.mem_write(sp, struct.pack("<II", 10, 20))  # h, user
        mu.reg_write(UC_ARM_REG_R0, draw_win)
        mu.reg_write(UC_ARM_REG_R1, 1)
        mu.reg_write(UC_ARM_REG_R2, 2)
        mu.reg_write(UC_ARM_REG_R3, 3)
        mu.reg_write(UC_ARM_REG_SP, sp)
        mu.reg_write(UC_ARM_REG_LR, 0xF0000)
        mu.emu_start(0x0088BD24, 0xF0000, count=20000)
        return mu.reg_read(UC_ARM_REG_R0), calls

    # Positive: matching task and win -> reaches low_box_fill
    r0, calls = run(0x111, 0x111, 0x222, 0x222)
    print(f"  [OK] emu positive: r0=0x{r0:X} calls={calls}")
    assert "low_box_fill" in calls, "positive control: box_fill should reach low_box_fill"

    # Negative: wrong task -> returns 0xD, no low fill
    r0, calls = run(0x111, 0x999, 0x222, 0x222)
    print(f"  [OK] emu negative (wrong task): r0=0x{r0:X} calls={calls}")
    assert r0 == 0xD, "negative control: wrong task must return 0xD"
    assert "low_box_fill" not in calls

    # Negative: wrong win -> returns 0xD
    r0, calls = run(0x111, 0x111, 0x222, 0x333)
    print(f"  [OK] emu negative (wrong win): r0=0x{r0:X} calls={calls}")
    assert r0 == 0xD, "negative control: wrong win must return 0xD"
    assert "low_box_fill" not in calls


def main():
    path = sys.argv[1] if len(sys.argv) > 1 else DEC_DEFAULT
    if not os.path.isabs(path):
        # try relative to cwd, then repo root-ish
        if not os.path.exists(path):
            alt = os.path.join(os.path.dirname(os.path.dirname(__file__)), path)
            if os.path.exists(alt):
                path = alt
    print(f"image: {path}")
    img = load_image(path)
    print(f"size: {len(img)} sha256: {hashlib.sha256(img).hexdigest()}")

    checks = [
        ("guarded primitives", check_guarded_primitives),
        ("negative guard control", check_negative_guard),
        ("box calls low fill", check_box_calls_low),
        ("gui_redraw clip+callback", check_gui_redraw_clip),
        ("clip set/restore structure", check_clip_set_restores),
        ("gctx magic check", check_ctx_magic),
        ("window_create stores cb/user", check_window_create_stores_callback),
        ("no forbidden insns in guarded", check_no_forbidden_in_guarded),
        ("bitmap prim dispatch", check_bitmap_dispatch),
        ("low_box_fill buffer use", check_low_box_fill_buffer_use),
        ("emulated box guard pos/neg", emulate_box_guard),
    ]
    failed = 0
    for name, fn in checks:
        print(f"\n== {name} ==")
        try:
            fn(img)
        except Exception as e:
            failed += 1
            print(f"  [FAIL] {e}")
    if failed:
        print(f"\nFAILED: {failed} checks")
        return 1
    print(f"\nPASS: {len(checks)} checks")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
