import sys
sys.path.insert(0, "/mnt/c/Users/Ari/.t3/projects/silver-lantern/tools")
from fw_analyze import FW
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
f = FW(ROM, base=0xFF810000)
for a in [0xFFB171C0, 0xFFB21D50, 0xFF8100BC, 0xFFAAEBC4, 0xFFAAEBB4, 0xFFAAEBF4, 0xFFAAEC00, 0xFFB1195C, 0xFF930B24]:
    inr = f.inrange(a)
    w = f.u32(a) if inr else None
    print(hex(a), "inrange:", inr, "first_word:", hex(w) if w is not None else "N/A")