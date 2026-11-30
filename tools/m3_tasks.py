import sys, re
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
# Find all plausible task-name strings (short CamelCase / mixed)
names = set()
for m in re.finditer(rb'[\x20-\x7e]{4,24}', f.d):
    t = m.group().decode('latin1')
    if any(k in t for k in ['Task','task','Main','Init','Mgr','Mgr']):
        if all(c.isalnum() or c in '_.' for c in t):
            names.add(t)
for n in sorted(names)[:60]:
    print(n)