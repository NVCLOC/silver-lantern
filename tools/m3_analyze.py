import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
f = FW("/tmp/30d106.dec", base=0xFF810000)
print("ROM size:", len(f.d), "bytes; base", hex(f.base))
print("end", hex(f.base+len(f.d)))
for a in [0xFFFF8AE0, 0xFFFF89F0, 0xF8000004, 0x0001B7D8, 0x0001BAC8, 0x00180000]:
    print(hex(a), "inrange:", f.inrange(a))
for v in [0x00180000, 0x00200000, 0x00800000, 0x0017E000, 0x00170000, 0x00001900]:
    print("pool_refs", hex(v), len(f.pool_refs(v)))
for s in ["sysMemTop","memPool","VxWorks","kernelInit","usrInit","usrRoot","EnableBootDisk","DisableBootDisk"]:
    hits = f.find_str(s)
    print(s, "->", [hex(h) for h in hits[:8]])
PYEOF