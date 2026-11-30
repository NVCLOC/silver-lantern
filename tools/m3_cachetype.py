import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
# MRC p15, 0, Rd, c0, c0, 0 (cache type register) = 0xEE10xF10 with bit 20=1
count = 0
locs = []
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    if (w & 0xFFF0FFF0) == 0xEE100F10:
        count += 1
        if len(locs) < 20:
            locs.append((base + i, w))
print("MRC p15 c0 (cache type) occurrences:", count)
for a, w in locs:
    print(hex(a), hex(w))