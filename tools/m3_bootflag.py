import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# EnableBootDisk @ 0xFF9373C8, DisableBootDisk @ 0xFF9374AC
for addr in [0xFF9373C8, 0xFF9374AC]:
    print("=== %s ===" % hex(addr))
    f.dis(addr, 16)
# Are they in range?
print("inrange EnableBootDisk:", f.inrange(0xFF9373C8), "DisableBootDisk:", f.inrange(0xFF9374AC))