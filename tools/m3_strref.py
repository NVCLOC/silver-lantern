import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# xrefs to string "Startup" at 0xFF810F50
refs = f.xrefs_to(0xFF810F50)
print("xrefs to 'Startup' string:", len(refs))
for r in refs[:10]:
    print(hex(r))