import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    if (w & 0x0F000000) == 0x0E000000 and (w & 0x00000F00) == 0x00000F00 and not (w & 0x00100000):
        crn = (w >> 16) & 0xF
        if crn in (5, 6):
            a = base + i
            if 0xFF810000 <= a <= 0xFF813000:
                print(hex(a), hex(w))