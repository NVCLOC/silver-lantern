import sys
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/flasher.bin"
data = open(ROM, "rb").read()
print("flasher size:", len(data))
# show first 0xC0 bytes
for i in range(0, 0xC0, 4):
    import struct
    w = struct.unpack_from("<I", data, i)[0]
    print(f"{0x800000+i:08x}: {w:08x}")