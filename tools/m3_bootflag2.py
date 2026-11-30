import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
print("=== EnableBootDisk @ 0xFF9373C8 (full) ===")
f.dis(0xFF9373C8, 40)
print("=== DisableBootDisk @ 0xFF9374AC (full) ===")
f.dis(0xFF9374AC, 40)