import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# disassemble 0xFF810BE0..0xFF810C10 (12 insns) with literals
f.dis(0xFF810BE0, 12)
print()
# Also show the literal pool at 0xFF810C50.. 
print("literal pool around 0xFF810C60:")
for a in range(0xFF810C58, 0xFF810C70, 4):
    print(hex(a), hex(f.u32(a)))