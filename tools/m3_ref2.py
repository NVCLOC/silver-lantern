import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
refs = f.pool_refs(0xFF810E84)
print("pool_refs to 0xFF810E84:", len(refs))
for r in refs[:10]:
    print(hex(r))
# also ldr_refs
lr = f.ldr_refs(0xFF810E84)
print("ldr_refs:", len(lr), [hex(x) for x in lr[:10]])