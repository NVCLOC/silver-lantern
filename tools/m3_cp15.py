import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
# MCR p15, 0, Rd, c9, ... (cache lockdown) : opcode 0xEE09xxxx with bits 20-23 = 0 (MCR) and bits 0-3 = 0/1
# Mask: 0xFFF0FFF0, match: 0xEE000F10 (MCR p15, c9, c0/c1) or 0xEE000F30
targets = [0xEE090F10, 0xEE090F30, 0xEE090F50, 0xEE090F70]
# more general: MCR p15 any c9
count = 0
locs = []
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    if (w & 0xFFF0FFF0) in (0xEE000F10, 0xEE000F30, 0xEE000F50, 0xEE000F70, 0xEE000F90, 0xEE000FB0):
        # MCR (bit 20 = 0) not MRC (bit 20 = 1)
        if not (w & 0x00100000):
            count += 1
            if len(locs) < 40:
                locs.append((base + i, w))
print("MCR p15 c9 (cache lockdown) occurrences:", count)
for a, w in locs:
    print(hex(a), hex(w))