import struct
rom = open("/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin","rb").read()
base = 0xFF810000
def u32(a): return struct.unpack_from("<I", rom, a-base)[0]
for a in [0xFF810C0C, 0xFF810C18, 0xFF810C60]:
    print(hex(a), hex(u32(a)))
print("bss_end 0x17e838 <= 0x180000?", 0x17e838 <= 0x180000)
print("ROM size", len(rom), "end", hex(base+len(rom)))