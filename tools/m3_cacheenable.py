import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
for a in [0xFFB30170, 0xFFB30180]:
    fs = f.func_start(a)
    print(hex(a), "-> func_start", hex(fs) if fs else "none")
# disassemble 0xFFB30160..0xFFB30190
f.dis(0xFFB30160, 8)