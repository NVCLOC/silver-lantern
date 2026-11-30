import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# strings near the function starts
for a in [0xFFB2FDE4, 0xFFB29930, 0xFFB2FE40]:
    # find nearest string references (pool_refs for the func addr)
    refs = f.xrefs_to(a)
    print(hex(a), "xrefs:", len(refs), [hex(x) for x in refs[:5]])
# search for cache-related strings
for s in ["flush", "Flush", "clean", "Clean", "invalidate", "Invalidate", "lock", "Lock"]:
    hits = f.find_str(s)
    # only those near our functions
    near = [h for h in hits if 0xFFB29000 <= h <= 0xFFB31000]
    if near:
        print(s, "near cache funcs:", near[:5])