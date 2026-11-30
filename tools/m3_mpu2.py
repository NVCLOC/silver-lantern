import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
count5 = 0; count6 = 0
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    # MCR p15 (bit20=0), coproc 15 (bits 8-11 = 0xF? no, p15 is coproc 15 = bits 8-11 = 0xF? Actually p15 = 15 = 0xF in bits 8-11)
    if (w & 0x0F000000) == 0x0E000000 and (w & 0x00000F00) == 0x00000F00 and not (w & 0x00100000):
        crn = (w >> 16) & 0xF
        if crn == 5:
            count5 += 1
        elif crn == 6:
            count6 += 1
print("MCR p15, CRn=5:", count5)
print("MCR p15, CRn=6:", count6)