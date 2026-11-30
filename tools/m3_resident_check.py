import sys, struct
ROM = "/mnt/c/Users/Ari/.t3/projects/silver-lantern/artifacts/recovered_scratchpad/fw_dl/30d106/item1_MAIN_FIRMWARE.bin"
data = open(ROM, "rb").read()
base = 0xFF810000
def rd(a): return struct.unpack_from("<I", data, a-base)[0]
# Check 0xFF810F50 (Startup string) and 0xFF810F9C (Startup entry)
print("0xFF810F50:", repr(data[0xFF810F50-base:0xFF810F50-base+8]))
print("0xFF810F9C in range:", base <= 0xFF810F9C < base+len(data))
# Check the resident binary symbols
import subprocess
# parse nm output from build
import re
# Read the elf
elf_path = "/tmp/sl_res4/sl_res.elf"
# Use arm-none-eabi-nm
import os
if os.path.exists(elf_path):
    out = subprocess.check_output(["arm-none-eabi-nm", "-n", elf_path]).decode()
    for line in out.splitlines():
        if "sl_task" in line or "sl_hook" in line or "sl_task_name" in line or "startup_str" in line:
            print(line)
# Check sl_hook thunk value
print("\nVerifying thunk: 0xE51FF004 = ldr pc,[pc,#-4]")
print("At 0xFF811328+8 = 0xFF811330, minus 4 = 0xFF81132C (where sl_hook addr is stored)")