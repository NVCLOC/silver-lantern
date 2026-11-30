import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
for s in ["Shell", "shell", "tShell", "usrShell", "VxWorks", "spawn"]:
    hits = f.find_str(s)
    print(s, "->", len(hits), "hits", [hex(h) for h in hits[:6]])