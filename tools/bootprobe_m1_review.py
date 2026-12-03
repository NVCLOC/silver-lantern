#!/usr/bin/env python3
"""bootprobe_m1_review.py -- independent M1 review checks for the bootloader fact probe (b32e147).

Two offline checks that do not reuse tools/bootprobe_fir.py:

A. Static read/write access audit of the linked probe blob (R-60 item 2). A flow-sensitive,
   interprocedural taint analysis over every instruction of the blob's code. Taints:
     W  a window address: `add rd, rn, #0xF8000000` completed by `add rx, rd, #0x7F0000` (any
      other use of the half-formed value makes it F)
     F  any other flash-space value (an immediate or constant >= 0xF0000000, e.g. NONE)
     D  data read through a W address (ROM contents)
     K  a word loaded from the probe's search-key table (0xF0000004, 0xF8000000, ...)
   Taint flows through registers, stack slots and (coarsely) all blob RAM. `and rd, rn, #imm`
   bounds a value and clears taint. Rules: no store with a tainted base or index; no load whose
   base is F/D/K (W is the only flash-space base allowed); no tainted branch target; no CP15,
   PSR, SWI, BKPT, coprocessor or swap instruction; only known external call targets. The
   window-offset bound itself (every W base in [0, 0xFFFF]) is argued in the review from the
   loop bounds and checked dynamically by bootprobe_fir.py on edge ROMs; it is not re-proved here.
   Five binary mutants (store into the window, load through ROM data, CP15 write, store through
   a key, branch to ROM data) must each be rejected.

B. The flasher's protection-unit behaviour on the error path (R-60 item 1), from Canon's 1.0.6
   flasher (decrypted, loaded at 0x800000):
     B1 static: the only c6 writer (0x8D96AC) and PU-enable routine (0x8D9684) are called only
        inside the vm library; vmEnable (vmLibInfo+0x14) is called only with FALSE (0x8005B4);
        the c1 set-bits routine is reached only from vmEnable's TRUE path or when c1 bit 0 is
        already set (0x8FFE2C); globalMapInit (0x8E6DA8) does not apply sysPhysMemDesc.
        Every c1 write in the flasher (`mcr p15,0,rX,c1,c0,0`) is classified: only 0x8D9684
        (`orr #1`) and the masked setter 0x8D6C7C can set the PU bit; 0x8D9354, 0x8D945C and
        0x8D9698 only clear bits; 0x8D6CA4 and the c1 = 0x78 routine 0x8001E8 have no b/bl, no
        literal and no fall-through, so the +0x30 entry (0x800030 -> 0x800084 -> 0x8000BC)
        never resets c1: the PU state at entry is the card loader's.
     B2 static: sysPhysMemDesc entry 3 is [0xF8000000, 0xF8800000), valid; it holds the window.
     B3 emulated: from the flasher entry (0x800030), with a shadow CP15 that starts at the
        ARM946E-S reset value c1 = 0x78, Canon's code passes usrMmuInit with no c1/c6 write,
        samples "PU already on" = c1 bit 0 into 0x11234, and task tStartup (step 0x801180) reads
        flash data at 0xF8004000.. before the FIR check (0x8012C4) and the error dialog
        (0x801314) on the same task.
        Control: with the inherited c1 bit 0 set, 0x11234 must read 1, and the flasher must
        read the live c6 regions back (0x8D96DC) before its first c6 write (0x8D96AC): it
        extends the inherited region map, it does not establish one.

Usage: bootprobe_m1_review.py <30d00106 decrypted> <bootprobe.elf>
GPLv2. Part of Silver Lantern.
"""
import hashlib, struct, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
from capstone import arm as A

DEC_SHA = "2f6c14d6633395c1a0366538190bcfc2b72815ce973877f321620cbe68591a5f"
LOAD = 0x800000
BL_BASE = 0xF87F0000

md = Cs(CS_ARCH_ARM, CS_MODE_ARM)
md.detail = True


# ---------------------------------------------------------------- ELF (32-bit LE) symbols
def elf_blob(path):
    e = open(path, "rb").read()
    assert e[:4] == b"\x7fELF" and e[4] == 1 and e[5] == 1, "not an ELF32 LE file"
    shoff, = struct.unpack_from("<I", e, 0x20)
    shentsize, shnum, shstrndx = struct.unpack_from("<HHH", e, 0x2E)
    sh = [struct.unpack_from("<IIIIIIIIII", e, shoff + i * shentsize) for i in range(shnum)]
    name = lambda off: e[sh[shstrndx][4] + off:].split(b"\0")[0].decode()
    sec = {name(s[0]): s for s in sh}
    blob = sec[".blob"]
    data = e[blob[4]:blob[4] + blob[5]]
    symtab, strtab = sec[".symtab"], sec[".strtab"]
    syms = {}
    for o in range(symtab[4], symtab[4] + symtab[5], 16):
        st_name, value, size, info, _, shndx = struct.unpack_from("<IIIBBH", e, o)
        nm = e[strtab[4] + st_name:].split(b"\0")[0].decode()
        if nm and not nm.startswith("$"):
            syms[nm] = (value, info & 0xF)            # type 2 = FUNC, 1 = OBJECT
    return blob[3], data, syms


# ---------------------------------------------------------------- A. blob access audit
class Blob:
    def __init__(self, base, data, syms):
        self.base, self.data, self.end = base, data, base + len(data)
        self.funcs = sorted(v for v, t in syms.values() if t == 2)
        self.starts = sorted({v for v, _ in syms.values() if base <= v < base + len(data)} | {base})
        objs = {k: v for k, (v, t) in syms.items() if t == 1}
        self.rw_lo = min(v for k, v in objs.items() if k not in ("needle", "needle_len", "key"))
        self.key_lo, self.key_hi = objs["key"], objs["key"] + 20
        self.text_end = min(v for v in objs.values() if v >= self.funcs[-1])   # descent bound
        u32 = lambda a: struct.unpack_from("<I", data, a - base)[0]
        self.u32 = u32
        # recursive descent from every function entry: code = reached words, pool = their literals
        self.code, pool, work, self.bad = {}, set(), list(self.funcs), []
        while work:
            a = work.pop()
            if a in self.code or not (base + 8 <= a < self.text_end):
                continue
            i = next(md.disasm(data[a - base:a - base + 4], a), None)
            if i is None:
                self.bad.append((a, "undecodable word on a code path"))
                continue
            self.code[a] = i
            m = [o for o in i.operands if o.type == A.ARM_OP_MEM]
            if m and m[0].mem.base == A.ARM_REG_PC:
                pool.add(a + 8 + m[0].mem.disp)
            ops = i.operands
            ret = (i.id in (A.ARM_INS_BX,) and i.cc == A.ARM_CC_AL) or                   (any(o.type == A.ARM_OP_REG and o.reg == A.ARM_REG_PC for o in ops) and i.cc == A.ARM_CC_AL
                   and i.id in (A.ARM_INS_POP, A.ARM_INS_LDM, A.ARM_INS_LDR, A.ARM_INS_MOV))
            if i.id in (A.ARM_INS_B, A.ARM_INS_BL) and ops[0].type == A.ARM_OP_IMM:
                work.append(ops[0].imm)
            if not ret and not (i.id == A.ARM_INS_B and i.cc == A.ARM_CC_AL):
                work.append(a + 4)
        self.pool = pool
        self.text_end = max(set(self.code) | pool) + 4   # .rodata.str1 (unnamed strings) follows
        self.bad += [(a, "word in .text that is neither reached code nor a literal")
                     for a in range(base + 8, self.text_end, 4) if a not in self.code and a not in pool]
        self.bad += [(a, "literal that is also executed") for a in set(self.code) & pool]

    def obj(self, a):
        """Start of the blob symbol (function or object) containing a, else None."""
        if a is None or not (self.base <= a < self.end):
            return None
        return max(x for x in self.starts if x <= a)

    def obj_end(self, o):
        return min([x for x in self.starts if x > o] + [self.end])


EXTERNAL = {0x88BDB0, 0x88BD24, 0x874DE0, 0x88BAB0, 0x88F6D0, 0x806420}   # SL text/input [EXEC]
CANON_VARS = {0x1C20, 0x1C24}                                              # DLG_WIN, DLG_CTX
FORBIDDEN = {A.ARM_INS_MCR, A.ARM_INS_MRC, A.ARM_INS_MCR2, A.ARM_INS_MRC2, A.ARM_INS_MRS,
             A.ARM_INS_MSR, A.ARM_INS_SVC, A.ARM_INS_BKPT, A.ARM_INS_CDP, A.ARM_INS_CDP2,
             A.ARM_INS_LDC, A.ARM_INS_STC, A.ARM_INS_SWP, A.ARM_INS_SWPB, A.ARM_INS_CPS,
             A.ARM_INS_SRSDA, A.ARM_INS_RFEIA, A.ARM_INS_LDRD, A.ARM_INS_STRD}
STORES = {A.ARM_INS_STR, A.ARM_INS_STRB, A.ARM_INS_STRH, A.ARM_INS_STRT, A.ARM_INS_STRBT,
          A.ARM_INS_STM, A.ARM_INS_STMIB, A.ARM_INS_STMDA, A.ARM_INS_STMDB, A.ARM_INS_PUSH}
LOADS = {A.ARM_INS_LDR, A.ARM_INS_LDRB, A.ARM_INS_LDRH, A.ARM_INS_LDRSB, A.ARM_INS_LDRSH,
         A.ARM_INS_LDRT, A.ARM_INS_LDRBT, A.ARM_INS_LDM, A.ARM_INS_LDMIB, A.ARM_INS_LDMDA,
         A.ARM_INS_LDMDB, A.ARM_INS_POP}
SP, LR, PC = A.ARM_REG_SP, A.ARM_REG_LR, A.ARM_REG_PC
CLOBBER = [A.ARM_REG_R0, A.ARM_REG_R1, A.ARM_REG_R2, A.ARM_REG_R3, A.ARM_REG_R12, LR]


def audit(b):
    """Abstract interpretation of every blob function. A value is (const, taint, spoff, prov):
    const exact or None; taint subset of {W0, W, F, D, K}; spoff = offset from the function's
    entry sp; prov = ("o", blob object) | "RO" (into the read-only part) | "C" (Canon-owned) | None.
    Returns (violations, inventory)."""
    E = (None, frozenset(), None, None)
    BOT = (None, frozenset(), None, "B")          # never defined on this path (assumed unused)
    CANON = (None, frozenset(), None, "C")
    inv_cc = lambda c: c + 1 if c % 2 else c - 1
    viol, inv = set(), {"W": set(), "K": set(), "ext": set(), "store": {}}
    entry = {f: None for f in b.funcs}
    ret = {f: {} for f in b.funcs}
    mem = {}                                       # blob object -> joined stored value
    hook_entries = {b.u32(b.base), b.u32(b.base + 4)}   # sl_draw, sl_msg7: called by Canon

    def ro(p):
        return p == "RO" or (isinstance(p, tuple) and p[1] < b.rw_lo)

    def jv(x, y):
        if x is None or x == BOT:
            return y
        if y is None or y == BOT:
            return x
        c = x[0] if x[0] == y[0] else None
        p = x[3] if x[3] == y[3] else ("RO" if ro(x[3]) and ro(y[3]) else None)
        spo = x[2] if x[2] == y[2] else None
        if spo is None and (x[2] is not None or x[3] == "S") and (y[2] is not None or y[3] == "S"):
            p = "S"                                   # somewhere in the function's own frame
        return (c, x[1] | y[1], spo, p)

    def jsh(s, t):
        return {cc: {r: jv(s[cc][r], t[cc][r]) for r in s[cc] if r in t[cc]} for cc in s if cc in t}

    def js(s, t):
        if s is None:
            return t
        return {r: jv(s.get(r, BOT), t.get(r, BOT)) for r in set(s) | set(t)}

    def prov_of(c):
        o = b.obj(c)
        if o is not None:
            return ("o", o)
        return "C" if c in CANON_VARS else None

    def run_func(f):
        start = {SP: (None, frozenset(), 0, None)}
        if f in hook_entries:
            for r in (A.ARM_REG_R0, A.ARM_REG_R1, A.ARM_REG_R2, A.ARM_REG_R3, A.ARM_REG_R11):
                start[r] = CANON
        if entry[f]:
            for r in (A.ARM_REG_R0, A.ARM_REG_R1, A.ARM_REG_R2, A.ARM_REG_R3):
                if r in entry[f]:
                    v = entry[f][r]
                    start[r] = jv(start.get(r), (v[0], v[1], None, v[3]))
        fend = min([x for x in b.funcs if x > f] + [b.text_end])
        states, work, rstate, changed = {f: (start, {}, {})}, [f], None, False
        while work:
            a = work.pop()
            st, stk = dict(states[a][0]), dict(states[a][1])
            sh = {k: dict(v) for k, v in states[a][2].items()}   # cc -> values valid under cc
            i = b.code.get(a)
            if i is None:
                viol.add((a, "control flow into a non-code word"))
                continue
            ops, cond, succ, nxt = i.operands, i.cc != A.ARM_CC_AL, [], a + 4
            view = {**st, **sh.get(i.cc, {})} if cond else st
            old = dict(view)
            g = lambda r: view.get(r, BOT)

            def setr(r, v):
                if cond:
                    sh.setdefault(inv_cc(i.cc), {}).setdefault(r, st.get(r, BOT))
                    sh.setdefault(i.cc, {})[r] = v
                    st[r] = jv(st.get(r, BOT), v)
                else:
                    st[r] = v
                    for d in sh.values():
                        d.pop(r, None)
            if i.id in FORBIDDEN:
                viol.add((a, "forbidden instruction " + i.mnemonic))
            mops = [o for o in ops if o.type == A.ARM_OP_MEM]
            if i.id in STORES | LOADS and mops:
                m, is_store = mops[0].mem, i.id in STORES
                disp = -m.disp if getattr(mops[0], "subtracted", False) and m.disp > 0 else m.disp
                post = [o for o in ops if o.type == A.ARM_OP_IMM]
                if m.base == PC:
                    v = b.u32(a + 8 + disp)
                    setr(ops[0].reg, (v, frozenset("F") if v >= 0xF0000000 else frozenset(), None, prov_of(v)))
                else:
                    bv = g(m.base)
                    iv = g(m.index) if m.index else (0, frozenset(), None, None)
                    eff = 0 if post else disp
                    if is_store and (bv[1] or iv[1]):
                        viol.add((a, "store with tainted base/index " + "".join(sorted(bv[1] | iv[1]))))
                    if not is_store and m.index and iv[1] == {"W"} and not bv[1]:
                        bv, iv = iv, bv                            # [clean offset, window address]
                    if not is_store and ((bv[1] - {"W"}) or iv[1]):
                        viol.add((a, "load with tainted base/index " + "".join(sorted(bv[1] | iv[1]))))
                    exact = (bv[0] + eff) & 0xFFFFFFFF if bv[0] is not None and not m.index else None
                    if "W" in bv[1]:
                        if not is_store:
                            inv["W"].add(a)
                            setr(ops[0].reg, (None, frozenset("D"), None, None))
                    elif bv[2] is not None and not m.index:      # own stack frame
                        slot = bv[2] + eff
                        if is_store:
                            stk[slot] = g(ops[0].reg)
                            inv["store"][a] = "stack"
                        else:
                            setr(ops[0].reg, stk.get(slot, CANON if slot >= 0 else E))
                    else:
                        p = prov_of(exact) if exact is not None else ("S" if bv[2] is not None else bv[3])
                        if exact is not None and not (b.base <= exact < b.end) and exact not in CANON_VARS:
                            viol.add((a, "access to %#x outside the blob and known Canon variables" % exact))
                        if p == "S":
                            if is_store:
                                stk["any"] = jv(stk.get("any"), g(ops[0].reg))
                                inv["store"][a] = "stack (indexed)"
                            else:
                                setr(ops[0].reg, (None, frozenset().union(*[v[1] for v in stk.values()]), None, None))
                        elif is_store:
                            if isinstance(p, tuple) and not ro(p):
                                mem[p[1]] = jv(mem.get(p[1]), g(ops[0].reg))
                                inv["store"][a] = "%#x" % p[1]
                            else:
                                viol.add((a, "store through %s pointer" % (
                                    "read-only" if ro(p) else "Canon" if p == "C" else "unresolved")))
                        else:
                            if isinstance(p, tuple) and p[1] == b.key_lo:
                                inv["K"].add(a)
                                val = (None, frozenset("K"), None, None)
                            elif isinstance(p, tuple) and ro(p):
                                if exact is not None and i.id == A.ARM_INS_LDR:
                                    w = b.u32(exact & ~3)
                                    val = (w, frozenset(), None, prov_of(w))
                                elif i.id == A.ARM_INS_LDR and all(
                                        b.base <= b.u32(x) < b.rw_lo for x in range(p[1], b.obj_end(p[1]), 4)):
                                    val = (None, frozenset(), None, "RO")
                                else:
                                    val = E
                            elif ro(p):
                                val = E
                            elif isinstance(p, tuple):
                                val = mem.get(p[1], E)
                            elif p == "C":
                                val = CANON
                            else:                                   # unresolved: anything we stored
                                val = (None, frozenset().union(*[v[1] for v in mem.values()]), None, None)
                            if m.index or i.writeback:
                                val = (None,) + tuple(val[1:])
                            setr(ops[0].reg, val)
                    if i.writeback:
                        inc = post[0].imm if post else disp
                        if post and getattr(post[0], "subtracted", False):
                            inc = -inc
                        setr(m.base, ((bv[0] + inc) & 0xFFFFFFFF if bv[0] is not None else None, bv[1],
                                      bv[2] + inc if bv[2] is not None else None, bv[3]))
            elif i.id in STORES | LOADS:                         # push/pop/ldm/stm
                if i.id in (A.ARM_INS_PUSH, A.ARM_INS_POP):
                    base, wb, rl = SP, True, [o.reg for o in ops]
                else:
                    base, wb, rl = ops[0].reg, i.writeback, [o.reg for o in ops[1:]]
                bv, n = g(base), 4 * len(rl)
                if bv[1]:
                    viol.add((a, "block transfer with tainted base"))
                down = i.id in (A.ARM_INS_PUSH, A.ARM_INS_STMDB, A.ARM_INS_LDMDB)
                if bv[2] is None:
                    lo = None
                elif down:
                    lo = bv[2] - n
                elif i.id in (A.ARM_INS_LDMIB, A.ARM_INS_STMIB):
                    lo = bv[2] + 4
                else:
                    lo = bv[2]
                for k, r in enumerate(rl):
                    if i.id in STORES:
                        if lo is None:
                            viol.add((a, "block store off the stack"))
                        else:
                            stk[lo + 4 * k] = g(r)
                            inv["store"][a] = "stack"
                    else:
                        if lo is not None:
                            v = stk.get(lo + 4 * k, CANON if lo + 4 * k >= 0 else E)
                        else:
                            v = CANON if bv[3] == "C" else E
                        if r == PC and v[1]:
                            viol.add((a, "return address tainted"))
                        setr(r, v)
                if wb:
                    setr(base, (None, bv[1], (bv[2] + (-n if down else n)) if bv[2] is not None else None, bv[3]))
            elif i.id in (A.ARM_INS_MOV, A.ARM_INS_MVN) and len(ops) == 2 and ops[0].reg != PC:
                if ops[1].type == A.ARM_OP_IMM:
                    v = ops[1].imm & 0xFFFFFFFF
                    v = v if i.id == A.ARM_INS_MOV else ~v & 0xFFFFFFFF
                    setr(ops[0].reg, (v, frozenset(), None, prov_of(v) if v < 0x800000 else None))
                else:
                    v = g(ops[1].reg)
                    plain = i.id == A.ARM_INS_MOV and not ops[1].shift.type
                    setr(ops[0].reg, v if plain else (None, v[1], None, None))
            elif ops and ops[0].type == A.ARM_OP_REG and ops[0].reg != PC and i.id not in (
                    A.ARM_INS_CMP, A.ARM_INS_CMN, A.ARM_INS_TST, A.ARM_INS_TEQ,
                    A.ARM_INS_B, A.ARM_INS_BL, A.ARM_INS_BX, A.ARM_INS_BLX):
                srcs = ops[1:]
                regs_ = [g(o.reg) for o in srcs if o.type == A.ARM_OP_REG]
                t = frozenset().union(*[v[1] for v in regs_]) if regs_ else frozenset()
                imms = [o.imm & 0xFFFFFFFF for o in srcs if o.type == A.ARM_OP_IMM]
                c, spo, p = None, None, None
                if i.id in (A.ARM_INS_ADD, A.ARM_INS_SUB) and len(srcs) == 2 and srcs[0].type == A.ARM_OP_REG:
                    v0 = regs_[0]
                    if imms:
                        k = imms[0] if i.id == A.ARM_INS_ADD else -imms[0]
                        c = (v0[0] + k) & 0xFFFFFFFF if v0[0] is not None else None
                        spo = v0[2] + k if v0[2] is not None else None
                        p = prov_of(c) if c is not None and b.obj(c) is not None else v0[3]
                        if imms[0] == 0xF8000000 and i.id == A.ARM_INS_ADD:
                            t = (t - {"W"}) | {"W0"}
                        elif imms[0] == 0x7F0000 and i.id == A.ARM_INS_ADD and "W0" in v0[1]:
                            t = (t - {"W0"}) | {"W"}
                        elif "W0" in t or ("W" in t and imms[0] >= 0x10000):
                            t = (t - {"W0", "W"}) | {"F"}
                        elif imms[0] >= 0xF0000000:
                            t = t | {"F"}
                    else:                                         # base + (scaled) index
                        v1 = regs_[1] if len(regs_) > 1 else E
                        p = "S" if (v0[2] is not None or v0[3] == "S") and v1[2] is None and v1[3] != "S" else (
                            v0[3] if v1[3] is None else None)
                        if t & {"W0", "W"}:
                            t = (t - {"W0", "W"}) | {"F"}
                elif i.id == A.ARM_INS_AND and imms and imms[0] <= 0xFFFF:
                    t = frozenset()                               # bounded by the mask
                else:
                    if t & {"W0", "W"}:
                        t = (t - {"W0", "W"}) | {"F"}
                    if any(v >= 0xF0000000 for v in imms):
                        t = t | {"F"}
                setr(ops[0].reg, (c, frozenset(t), spo, p))
                if ops[0].reg == SP and spo is None:
                    viol.add((a, "untracked sp arithmetic"))
            # ---- control flow
            if i.id == A.ARM_INS_BL or (i.id == A.ARM_INS_B and ops[0].imm in b.funcs and ops[0].imm != f):
                tgt = ops[0].imm
                e = {r: g(r) for r in (A.ARM_REG_R0, A.ARM_REG_R1, A.ARM_REG_R2, A.ARM_REG_R3)}
                ne = js(entry[tgt], e)
                if ne != entry[tgt]:
                    entry[tgt], changed = ne, True
                for r in CLOBBER:
                    st[r] = ret[tgt].get(r, BOT)
                    for d in sh.values():
                        d.pop(r, None)
                if i.id == A.ARM_INS_B:
                    rstate = js(rstate, st)
                    if cond:
                        succ.append(nxt)
                else:
                    succ.append(nxt)
            elif i.id == A.ARM_INS_B:
                succ.append(ops[0].imm)
                if cond:
                    succ.append(nxt)
            elif i.id in (A.ARM_INS_BX, A.ARM_INS_BLX) or (
                    ops and ops[0].type == A.ARM_OP_REG and ops[0].reg == PC and i.id in (A.ARM_INS_LDR, A.ARM_INS_MOV)):
                if i.id == A.ARM_INS_LDR:
                    tv = (b.u32(a + 8 + ops[1].mem.disp), frozenset())
                else:
                    tv = old.get(ops[-1].reg, E)
                if tv[1]:
                    viol.add((a, "tainted branch target"))
                if tv[0] is None and not (ops[-1].type == A.ARM_OP_REG and ops[-1].reg == LR):
                    viol.add((a, "unresolved indirect branch"))
                if ops[-1].type == A.ARM_OP_REG and ops[-1].reg == LR:
                    rstate = js(rstate, {**st, **sh.get(i.cc, {})} if cond else st)
                elif tv[0] in EXTERNAL:
                    inv["ext"].add((a, tv[0]))
                    if i.id == A.ARM_INS_BLX:
                        for r in CLOBBER:
                            st[r] = CANON
                            for d in sh.values():
                                d.pop(r, None)
                        succ.append(nxt)
                    else:
                        rstate = js(rstate, st)
                else:
                    viol.add((a, "indirect branch to unknown target %s" % (hex(tv[0]) if tv[0] is not None else "?")))
                if cond:
                    succ.append(nxt)
            elif any(o.type == A.ARM_OP_REG and o.reg == PC for o in ops) and i.id in (A.ARM_INS_POP, A.ARM_INS_LDM):
                rstate = js(rstate, {**st, **sh.get(i.cc, {})} if cond else st)
                if cond:
                    succ.append(nxt)
            else:
                succ.append(nxt)
            if i.update_flags or i.id in (A.ARM_INS_CMP, A.ARM_INS_CMN, A.ARM_INS_TST, A.ARM_INS_TEQ):
                sh = {}
            for s_ in succ:
                if not (f <= s_ < fend):
                    viol.add((a, "branch leaves its function to %#x" % s_))
                    continue
                if cond and s_ != nxt:                      # taken conditional branch
                    nst, nsh = {**st, **sh.get(i.cc, {})}, {}
                elif cond:                                  # not taken (incl. conditional return)
                    nst, nsh = {**st, **sh.get(inv_cc(i.cc), {})}, sh
                else:
                    nst, nsh = st, sh
                cur = states.get(s_)
                new = (nst, stk, nsh) if cur is None else (
                    js(cur[0], nst), {k: jv(cur[1].get(k), stk.get(k)) for k in set(cur[1]) | set(stk)}, jsh(cur[2], nsh))
                if cur is None or new != cur:
                    states[s_] = new
                    work.append(s_)
        nr = {r: v for r, v in (rstate or {}).items() if r in CLOBBER}
        if nr != ret[f]:
            ret[f], changed = nr, True
        return changed

    for _ in range(60):
        before = dict(mem)
        viol.clear()
        ch = [run_func(f) for f in b.funcs]
        if not any(ch) and mem == before:
            break
    else:
        viol.add((0, "analysis did not converge"))
    viol.update(b.bad)
    return viol, inv


def part_a(base, data, syms):
    b = Blob(base, data, syms)
    viol, inv = audit(b)
    print("A. blob %#x..%#x: %d code words, %d pool words; RW from %#x; key table %#x" % (
        b.base, b.end, len(b.code), len(b.pool), b.rw_lo, b.key_lo))
    print("   window loads (W base): %s" % " ".join("%#x" % a for a in sorted(inv["W"])))
    print("   key-table loads (K): %s" % " ".join("%#x" % a for a in sorted(inv["K"])))
    print("   external targets: %s" % sorted({"%#x" % t for _, t in inv["ext"]}))
    for a, why in sorted(viol):
        print("   VIOLATION %#x: %s" % (a, why))
    assert not viol, "blob access audit failed"
    stores = [a for a, i in b.code.items() if i.id in STORES]
    assert sorted(inv["store"]) == sorted(stores), "a store was not resolved"
    tgt = {}
    for a in stores:
        tgt.setdefault(inv["store"][a], []).append(a)
    print("   %d stores, every target resolved: %s" % (len(stores), ", ".join(
        "%s x%d" % (k, len(v)) for k, v in sorted(tgt.items()))))
    print("   no store with a W/F/D/K base or index; none into code, rodata or Canon memory; 0 forbidden")
    # negative controls: binary mutants that must each be rejected
    wl = sorted(inv["W"])
    w_ldr = next(a for a in wl if b.code[a].id == A.ARM_INS_LDR and not b.code[a].operands[1].mem.index)
    dl = next(a for a in wl if b.code[a].id == A.ARM_INS_LDR and b.code[a + 4].id == A.ARM_INS_MOV
              and b.code[a + 4].operands[1].type == A.ARM_OP_IMM)
    rd = b.code[dl].operands[0].reg - A.ARM_REG_R0
    k_ld = sorted(inv["K"])[0]
    kr = b.code[k_ld].operands[0].reg - A.ARM_REG_R0
    muts = {
        "store into the window": (w_ldr, b.u32(w_ldr) & ~(1 << 20)),
        "load through ROM data": (dl + 4, 0xE5900000 | rd << 16 | rd << 12),
        "CP15 c6 write": (dl + 4, 0xEE060F10),
        "store through a search key": (k_ld + 4, 0xE5800000 | kr << 16 | 3 << 12),
        "branch to ROM data": (dl + 4, 0xE12FFF10 | rd),
    }
    for name, (at, word) in muts.items():
        d2 = bytearray(data)
        struct.pack_into("<I", d2, at - base, word)
        v2, _ = audit(Blob(base, bytes(d2), syms))
        assert v2, "control not rejected: " + name
        print("   control rejected: %-28s (%#x <- %08x): %s" % (name, at, word, sorted(v2)[0][1]))
    return len(muts)


# ---------------------------------------------------------------- B. flasher protection unit
def part_b(dec):
    from unicorn import Uc, UC_ARCH_ARM, UC_MODE_ARM, UC_HOOK_CODE, UC_HOOK_MEM_READ, UcError
    from unicorn.arm_const import UC_ARM_REG_R0, UC_ARM_REG_PC, UC_ARM_REG_LR, UC_ARM_REG_CPSR
    u32 = lambda a: struct.unpack_from("<I", dec, a - LOAD)[0]
    n = u32(LOAD + 0x28)
    W = struct.unpack("<%dI" % (n // 4), dec[:n // 4 * 4])
    def bl_sites(t):
        out = []
        for k, w in enumerate(W):
            if (w & 0x0F000000) == 0x0B000000 and w >> 28 != 0xF:
                off = w & 0xFFFFFF
                off -= (1 << 24) if off & 0x800000 else 0
                if LOAD + 4 * k + 8 + 4 * off == t:
                    out.append(LOAD + 4 * k)
        return out
    def lit_users(v):
        return [LOAD + 4 * k for k, w in enumerate(W) if w == v]
    def br_sites(t):                                   # b or bl, any condition
        out = []
        for k, w in enumerate(W):
            if (w & 0x0E000000) == 0x0A000000 and w >> 28 != 0xF:
                off = w & 0xFFFFFF
                off -= (1 << 24) if off & 0x800000 else 0
                if LOAD + 4 * k + 8 + 4 * off == t:
                    out.append(LOAD + 4 * k)
        return out
    def unreferenced(f):
        """No branch, no literal anywhere in the image, no fall-through into f."""
        whole = [i for i in range(0, len(dec) - 3, 4) if struct.unpack_from("<I", dec, i)[0] == f]
        prev = u32(f - 4)
        ret = prev in (0xE1A0F00E, 0xE12FFF1E) or (prev & 0xFFFF8000) == 0xE91B8000   # mov pc,lr / bx lr / ldmdb fp,{..pc}
        return not br_sites(f) and not whole and ret
    # B1
    assert u32(0x8D96B8) == 0xEE060F10 and u32(0x8D9690) == 0xEE011F10, "PU primitives moved"
    assert bl_sites(0x8D96AC) == [0x8FEA24, 0x8FEB78], "c6 writer has callers outside the vm library"
    assert bl_sites(0x8D9684) == [0x8FE938, 0x8FEC00], "PU enable has callers outside the vm library"
    assert lit_users(0x8D6C7C) == [0x8FEDE0, 0x903E00], "c1 set-bits routine referenced elsewhere"
    assert u32(0x8FE920) == 0xE59F302C and u32(0x8FE928) == 0xE3520000 and u32(0x8FE92C) == 0x0A000002, \
        "stateSet re-enable is not gated on the PU-on flag 0x11234"
    assert u32(0x8FFE2C) == 0xEBFFFEB4 and u32(0x8FFE34) == 0x0A000008, "cache enable not gated on c1 bit 0"
    # vmEnable: impl 0x8FEB98 sits only in the vm function table; its wrapper 0x8E6B2C only in
    # vmLibInfo (installed at 0x8E6F48 into 0x50C0+0x14); every load of that slot is at 0x8005A0/B0,
    # and the call passes FALSE (0x8005B4)
    assert bl_sites(0x8FEB98) == [] and lit_users(0x8FEB98) == [0x90486C], "vmEnable impl reachable directly"
    assert bl_sites(0x8E6B2C) == [] and lit_users(0x8E6B2C) == [0x8E6F90], "vmEnable wrapper reachable directly"
    slot = []
    for k, w in enumerate(W):
        if (w & 0x0F7F0000) == 0x051F0000 and w >> 28 == 0xE:
            t = 4 * k + 8 + ((w & 0xFFF) if w & 0x800000 else -(w & 0xFFF))
            if 0 <= t < n and W[t // 4] == 0x50C0:
                rd = (w >> 12) & 15
                for j in range(k + 1, min(k + 12, len(W))):
                    x = W[j]
                    # ldr rX, [rd, #+0x14] (pre-indexed, up) in the 12 words after the literal load
                    if (x & 0x0F9F0FFF) == (0x05900014 | rd << 16):
                        slot.append(LOAD + 4 * j)
    assert sorted(set(slot)) == [0x8005A0, 0x8005B0], "vmLibInfo+0x14 loaded elsewhere: %s" % [hex(x) for x in slot]
    assert u32(0x8005B4) == 0xE3A00000 and u32(0x8005BC) == 0xE1A0F002, "vmEnable call no longer passes FALSE"
    assert u32(0x8E6DB0) == 0xE1A00004, "globalMapInit uses its descriptor argument"
    print("B1. c6 writer 0x8D96AC <- %s; PU enable 0x8D9684 <- %s; vmEnable(FALSE) only (0x8005B4);"
          " re-enable gated on 0x11234 / c1 bit 0; globalMapInit ignores sysPhysMemDesc" % (
              [hex(x) for x in bl_sites(0x8D96AC)], [hex(x) for x in bl_sites(0x8D9684)]))
    # every c1 write: mcr p15, 0, rX, c1, c0, 0 (condition AL)
    c1w = [LOAD + 4 * k for k, w in enumerate(W) if (w & 0xFFFF0FFF) == 0xEE010F10]
    assert c1w == [0x8001EC, 0x8D6C98, 0x8D6CC8, 0x8D939C, 0x8D9470, 0x8D9690, 0x8D96A4], \
        "c1 writers changed: %s" % [hex(x) for x in c1w]
    assert u32(0x8D9394) == 0xEE112F10 and u32(0x8D9398) == 0xE3C22004, "0x8D939C is not c1 &= ~4"
    assert u32(0x8D9468) == 0xEE112F10 and u32(0x8D946C) == 0xE3C22A01, "0x8D9470 is not c1 &= ~0x1000"
    assert u32(0x8D9698) == 0xEE110F10 and u32(0x8D969C) == 0xE3C00005 and u32(0x8D96A0) == 0xE3C00A01, \
        "0x8D96A4 is not c1 &= ~0x1005"
    assert u32(0x8D9684) == 0xEE111F10 and u32(0x8D9688) == 0xE3811001, "0x8D9690 is not c1 |= 1"
    assert u32(0x8001E8) == 0xE3A01078, "0x8001EC does not write c1 = 0x78"
    assert unreferenced(0x8001E8) and unreferenced(0x8D6CA4), "c1 = 0x78 routine or shadow setter is reachable"
    assert not unreferenced(0x8D9684) and not unreferenced(0x8D6C7C) and not unreferenced(0x8000BC), \
        "control: the reference check misses a bl / a literal"
    # the loader's +0x30 entry: b 0x800084; ... ldr pc, =0x8000BC (romStart -> usrInit 0x800F98)
    assert u32(0x800034) == 0xEA000012 and u32(0x8000A4) == 0xE51FF004 and u32(0x8000A8) == 0x8000BC \
        and u32(0x8000EC) == 0xEB0003A9, "+0x30 entry path changed"
    print("    c1 writers %s: PU bit set only by 0x8D9684 / masked 0x8D6C7C; 0x8D9354, 0x8D945C, 0x8D9698"
          " clear only; 0x8001E8 (c1 = 0x78) and 0x8D6CA4 unreferenced; +0x30 entry -> 0x8000BC never"
          " resets c1" % " ".join("%#x" % x for x in c1w))
    # B2: sysPhysMemDesc (.data image 0x900D40 -> RAM 0x1900)
    assert u32(0x8000F4) == 0x5570 and u32(0x8000F8) == 0x900D40 and u32(0x800CE8) == 0x1918
    ram = lambda a: u32(a - 0x1900 + 0x900D40)
    cnt = ram(0x197C)
    desc = [[ram(0x1918 + 20 * k + 4 * j) for j in range(5)] for k in range(cnt)]
    cover = [d for d in desc if d[0] <= BL_BASE and BL_BASE + 0x10000 <= d[0] + d[2]]
    assert cover == [[0xF8000000, 0xF8000000, 0x800000, 0x3F, 0x05]], "window not in a valid descriptor"
    print("B2. sysPhysMemDesc: %d entries; window inside [0xF8000000,0xF8800000) state 0x05" % cnt)
    # B3: emulation
    def boot(c1_in):
        uc = Uc(UC_ARCH_ARM, UC_MODE_ARM)
        uc.mem_map(0, 0x08000000); uc.mem_map(0x10000000, 0x08000000)
        uc.mem_map(0xC0000000, 0x01000000); uc.mem_map(0xF8000000, 0x00800000); uc.mem_map(0xFF800000, 0x00800000)
        uc.mem_write(LOAD, dec)
        cp, log, ev = {(0, 1, 0, 0): c1_in}, [], {}
        regs = [UC_ARM_REG_R0 + k for k in range(13)]
        from unicorn.arm_const import UC_ARM_REG_SP
        regs += [UC_ARM_REG_SP, UC_ARM_REG_LR, UC_ARM_REG_PC]
        def cp15(uc, a, size, _):
            w = struct.unpack("<I", uc.mem_read(a, 4))[0]
            fl = uc.reg_read(UC_ARM_REG_CPSR) >> 28
            Z, C = (fl >> 2) & 1, (fl >> 1) & 1
            ok = {0: Z, 1: not Z, 2: C, 3: not C, 14: 1}.get(w >> 28, 1)
            if ok:
                key = ((w >> 21) & 7, (w >> 16) & 15, w & 15, (w >> 5) & 7)
                rdn = (w >> 12) & 15
                if w & (1 << 20):
                    uc.reg_write(regs[rdn], cp.get(key, 0)); log.append((a, key, cp.get(key, 0), "r"))
                else:
                    cp[key] = uc.reg_read(regs[rdn]); log.append((a, key, cp[key], "w"))
            uc.reg_write(UC_ARM_REG_PC, a + 4)
        for k, w in enumerate(W):
            a = LOAD + 4 * k
            if (w & 0x0F000F10) == 0x0E000F10 and w >> 28 == 0xE and (0x800190 <= a < 0x800220 or 0x8D3000 <= a < 0x8DA910):
                uc.hook_add(UC_HOOK_CODE, cp15, begin=a, end=a)
        def dma(uc, a, size, _):
            from unicorn.arm_const import UC_ARM_REG_R1, UC_ARM_REG_R2
            s, d, m = uc.reg_read(UC_ARM_REG_R0), uc.reg_read(UC_ARM_REG_R1), uc.reg_read(UC_ARM_REG_R2)
            uc.mem_write(d, bytes(uc.mem_read(s, 4 * m))); uc.reg_write(UC_ARM_REG_PC, uc.reg_read(UC_ARM_REG_LR))
        uc.hook_add(UC_HOOK_CODE, dma, begin=0x8000FC, end=0x8000FC)
        def mark(uc, a, size, _):
            ev.setdefault(a, len(ev))
        for a in (0x800C20, 0x8010C4, 0x801180, 0x8012C4, 0x801314):
            uc.hook_add(UC_HOOK_CODE, mark, begin=a, end=a)
        def fr(uc, acc, a, size, val, _):
            if "read" not in ev:
                ev["read"] = (a, uc.reg_read(UC_ARM_REG_PC), struct.unpack("<I", uc.mem_read(0x11234, 4))[0])
                uc.emu_stop()
        uc.hook_add(UC_HOOK_MEM_READ, fr, begin=0xF8000000, end=0xF87FFFFF)
        try:
            uc.emu_start(0x800030, 0, count=200_000_000)
        except UcError as e:
            ev["error"] = str(e)
        return ev, log, cp
    ev, log, cp = boot(0x78)
    assert "read" in ev, "emulated boot did not reach a flash read: %s" % ev
    addr, pc, flag = ev["read"]
    assert 0x800C20 in ev and 0x8010C4 in ev and 0x801180 in ev, "read not after usrMmuInit / tStartup step"
    assert 0x8012C4 not in ev and 0x801314 not in ev, "read is not before the FIR check and the dialog"
    assert not [x for x in log if x[1][1] in (1, 6) and x[3] == "w"], "flasher wrote c1/c6 on its boot path"
    assert flag == 0 and BL_BASE // 0x800000 == addr // 0x800000 and pc == 0x8CD918
    assert cp[(0, 1, 0, 0)] & 1 == 0
    print("B3. emulated boot: usrMmuInit done, no c1/c6 write, PU-on flag 0x11234 = %d; tStartup (0x801180)"
          " reads flash %#x at pc %#x before the FIR check and the dialog" % (flag, addr, pc))
    ev2, log2, cp2 = boot(0x79)
    assert "read" in ev2 and ev2["read"][2] == 1, "control: inherited PU-on not sampled"
    seq = [(x[0], x[1][1], x[1][2], x[3]) for x in log2 if x[1][1] == 6]
    w6 = [k for k, s in enumerate(seq) if s[3] == "w"]
    assert w6, "control: an inherited PU did not make the flasher touch c6"
    assert {seq[k][0] for k in w6} <= set(range(0x8D96B8, 0x8D96D8, 4)), "c6 written outside 0x8D96AC"
    back = [s for s in seq[:w6[0]] if s[3] == "r" and 0x8D96E4 <= s[0] <= 0x8D9700]
    assert sorted({s[2] for s in back}) == list(range(8)), "c6 not read back before the first c6 write"
    new = {k[2]: v for k, v in cp2.items() if k[1] == 6 and v}
    assert new == {0: 0x1F8019}, "control: unexpected region use %s" % new
    assert cp2[(0, 1, 0, 0)] & 1, "control: PU not re-enabled"
    print("    control: inherited c1 = 0x79 -> 0x11234 = 1; Canon reads c6 back (0x8D96DC), fills the first"
          " free region (r0 := 0x1F8019, 8 KB at 0x1F8000) through 0x8D96AC and re-enables: it extends the"
          " inherited map, it does not establish one")
    return 2


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    dec = open(sys.argv[1], "rb").read()
    if hashlib.sha256(dec).hexdigest() != DEC_SHA:
        sys.exit("refusing: not the decrypted 30D 1.0.6 FIR (addresses are pinned)")
    base, data, syms = elf_blob(sys.argv[2])
    print("blob sha256 %s (%d B)" % (hashlib.sha256(data).hexdigest(), len(data)))
    na = part_a(base, data, syms)
    nb = part_b(dec)
    print("RESULT: PASS (A: access audit + %d controls; B: PU trace + %d controls; offline)" % (na, nb))


if __name__ == "__main__":
    main()
