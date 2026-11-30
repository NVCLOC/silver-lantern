import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# Find xrefs to CreateTask (0xFFB171C0)
refs = f.bl_refs(0xFFB171C0)
print("BL refs to CreateTask:", len(refs))
for r in refs[:40]:
    print(hex(r))