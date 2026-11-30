import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
# MCR p15, 0, Rd, c6, ... (MPU region) = 0xEE0xxxxx with CRn=6
# MCR p15, 0, Rd, c5, ... (MPU access control) = CRn=5
count6 = 0; count5 = 0
locs6 = []; locs5 = []
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    if (w & 0xFFF0FFF0) in (0xEE000F60, 0xEE000F62, 0xEE000F64, 0xEE000F66, 0xEE000F68, 0xEE000F6A, 0xEE000F6C, 0xEE000F6E) and not (w & 0x00100000):
        if (w >> 16) & 0xF == 6:
            count6 += 1
            if len(locs6) < 30: locs6.append((base+i, w))
    if (w & 0xFFF0FFF0) in (0xEE000F50, 0xEE000F52, 0xEE000F54, 0xEE000F56, 0xEE000F58, 0xEE000F5A, 0xEE000F5C, 0xEE000F5E) and not (w & 0x00100000):
        if (w >> 16) & 0xF == 5:
            count5 += 1
            if len(locs5) < 30: locs5.append((base+i, w))
print("MPU region (c6) MCR:", count6)
for a, w in locs6[:15]: print(" ", hex(a), hex(w))
print("MPU access (c5) MCR:", count5)
for a, w in locs5[:15]: print(" ", hex(a), hex(w))