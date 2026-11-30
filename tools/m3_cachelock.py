import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# Disassemble the cache lock routine cluster
print("=== 0xFFB2FE40.. (cache lock?) ===")
f.dis(0xFFB2FE40, 60)
print("=== 0xFFB29940.. ===")
f.dis(0xFFB29940, 12)