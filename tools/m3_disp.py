import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
for v in [0x0001B7D8, 0x0001BAC8, 0x00008B44]:
    refs = f.pool_refs(v)
    print(hex(v), "pool_refs:", len(refs), refs[:5])
# search for DispCon / 0xC0F14000
for s in ["DispCon", "BmpDDev", "TransferNormalScreen"]:
    print(s, f.find_str(s)[:3])