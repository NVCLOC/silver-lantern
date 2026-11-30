import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
print("=== 0xFFB336AC (12) ===")
f.dis(0xFFB336AC, 12)
print("=== 0xFFB3C950 (8) ===")
f.dis(0xFFB3C950, 8)
print("=== 0xFF8103A0 kernelInit (16) ===")
f.dis(0xFF8103A0, 16)