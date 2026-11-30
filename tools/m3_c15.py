import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
# MCR p15, 0, Rd, c15, c8, #2 = 0xEE0F0F58? Let's search for the encoding
# from self-refresh: 0xee0f0f58? Actually 0xEE0F0F58 was in our earlier search (0xff810138)
# Let's find all MCR p15 with c15
count = 0
locs = []
for i in range(0, len(data)-3, 4):
    w = struct.unpack_from("<I", data, i)[0]
    # MCR p15: 0xEE0xxxxx with bit20=0, bits 8-11 (coproc) = 0 (p15), bits 0-3 opcode2
    if (w & 0xFFF0FFF0) == 0xEE000F50 and not (w & 0x00100000):
        # c15 = 15 in bits 0-3 of the CRn field? Actually c15 is coproc reg 15
        # MCR p15, op1, Rd, CRn, CRm, op2: encoding 0xEE0{op1}{Rd}{CRn}{CRm}{op2}
        # We want CRn=15 (0xF) in bits 16-19
        if (w >> 16) & 0xF == 0xF:
            count += 1
            if len(locs) < 30:
                locs.append((base + i, w))
print("MCR p15, *, Rd, c15, ... occurrences:", count)
for a, w in locs:
    print(hex(a), hex(w))