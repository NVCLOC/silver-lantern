import struct, re, sys
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM
class FW:
    def __init__(s, path, base=0xFF810000):
        s.d=open(path,"rb").read(); s.base=base; s.md=Cs(CS_ARCH_ARM,CS_MODE_ARM); s.md.detail=False
        s.words=None
    def u32(s,a): return struct.unpack_from("<I",s.d,a-s.base)[0]
    def inrange(s,a): return s.base<=a<s.base+len(s.d)
    def find_str(s,txt):
        return [s.base+m.start() for m in re.finditer(re.escape(txt.encode()),s.d)]
    def cstr(s,a):
        if not s.inrange(a): return None
        o=a-s.base; e=s.d.find(b"\0",o,o+200)
        t=s.d[o:e]
        return t.decode("latin1") if e>o and all(32<=c<127 or c in (9,10) for c in t) else None
    def pool_refs(s,val):
        out=[]; pat=struct.pack("<I",val); i=0
        while True:
            i=s.d.find(pat,i)
            if i<0: break
            if i%4==0: out.append(s.base+i)
            i+=1
        return out
    def ldr_refs(s,pooladdr, window=4096):
        # find LDR Rx,[PC,#imm] that load pooladdr, on either side of the literal pool
        out=[]
        start=max(s.base,pooladdr-window)
        end=min(s.base+len(s.d),pooladdr+window)
        for a in range(start,end,4):
            w=s.u32(a)
            if (w & 0x0F7F0000)==0x051F0000:  # LDR Rd,[PC,#+-imm]
                imm=w&0xFFF; up=(w>>23)&1
                tgt=a+8+(imm if up else -imm)
                if tgt==pooladdr: out.append(a)
        return out
    def xrefs_to(s,val):
        r=[]
        for p in s.pool_refs(val): r+=s.ldr_refs(p)
        return r
    def bl_refs(s,target):
        out=[]
        for o in range(0,len(s.d)-3,4):
            w=struct.unpack_from("<I",s.d,o)[0]
            if (w&0x0F000000)==0x0B000000:   # BL only, not a plain B
                off=w&0xFFFFFF
                if off&0x800000: off-=0x1000000
                a=s.base+o
                if a+8+off*4==target: out.append(a)
        return out
    def func_start(s,a,maxback=0x2000):
        for x in range(a,max(s.base,a-maxback),-4):
            w=s.u32(x)
            if (w&0xFFFF0000)==0xE92D0000: return x   # STMFD SP!,{..}
        return None
    def dis(s,a,n=40,ann=True):
        o=a-s.base
        for ins in s.md.disasm(s.d[o:o+n*4],a):
            extra=""
            if ann and ins.mnemonic.startswith("ldr") and "[pc" in ins.op_str:
                try:
                    imm=int(ins.op_str.split("#")[1].rstrip("]"),0)
                    v=s.u32(ins.address+8+imm); st=s.cstr(v)
                    extra=f"   ; =0x{v:08x}"+(f' "{st}"' if st else "")
                except Exception: pass
            print(f"{ins.address:08x}: {ins.mnemonic:8s} {ins.op_str}{extra}")
