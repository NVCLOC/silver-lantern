import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
print("=== usrInit @ 0xFF810B6C (40 insns) ===")
f.dis(0xFF810B6C, 40)
print("\n=== usrRoot @ 0xFF810A10 (40 insns) ===")
f.dis(0xFF810A10, 40)