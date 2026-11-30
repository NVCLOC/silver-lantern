import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
for s in ["cache", "Cache", "lock", "Lock", "unlock", "Unlock", "icache", "dcache", "TCM"]:
    hits = f.find_str(s)
    print(s, "->", len(hits), [hex(h) for h in hits[:8]])