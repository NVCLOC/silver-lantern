import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# find function start (STMFD) before 0xFF8112F0
fs = f.func_start(0xFF8112F0)
print("func_start:", hex(fs) if fs else "none")
if fs:
    f.dis(fs, 8)