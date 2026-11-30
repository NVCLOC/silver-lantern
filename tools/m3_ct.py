import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
print("=== CreateTask @ 0xFFB171C0 (12) ===")
f.dis(0xFFB171C0, 12)
# strings referenced
for a in range(0xFFB171C0, 0xFFB171C0+48, 4):
    w = f.u32(a)
    if 0xFF810000 <= w < 0xFFB665C0:
        s = f.cstr(w)
        if s: print(hex(a), "->", repr(s[:60]))