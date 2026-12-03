"""Pack one closed ARM module (A:/SL/ENGINE.BIN) and emit its paired pair.inc."""
import hashlib
import pathlib
import struct
import subprocess
import sys

cross, out = sys.argv[1], pathlib.Path(sys.argv[2])
elf = out / "engine.elf"


def run(tool, *args):
    return subprocess.check_output([cross + tool, *args], text=True)


if run("nm", "-u", elf).strip():
    raise ValueError("undefined module symbol")
symbols = {p[2]: int(p[0], 16) for line in run("nm", "-n", elf).splitlines()
           if len(p := line.split()) == 3}
size, total = symbols["image_end"], symbols["memory_end"]
if symbols.get("q7_entry") != 0 or not 0 < size <= total <= 256 * 1024:
    raise ValueError(f"module layout invalid: q7_entry={symbols.get('q7_entry')} size={size} total={total}")
raw = out / "engine.bin"
run("objcopy", "-O", "binary", "--pad-to", str(size), elf, raw)
code = raw.read_bytes()
if len(code) != size:
    raise ValueError("module file size")
offsets = []
for line in run("readelf", "-rW", elf).splitlines():
    p = line.split()
    if len(p) < 3 or not p[2].startswith("R_ARM_"):
        continue
    if p[2] in ("R_ARM_CALL", "R_ARM_JUMP24", "R_ARM_V4BX", "R_ARM_REL32"):
        continue
    if p[2] != "R_ARM_ABS32":
        raise ValueError(line)
    offset = int(p[0], 16)
    if offset % 4 or offset > size - 4 or struct.unpack_from("<I", code, offset)[0] >= total:
        raise ValueError("invalid fixup " + line)
    offsets.append(offset)
offsets.sort()
if len(set(offsets)) != len(offsets):
    raise ValueError("duplicate fixup")
packed = (struct.pack("<4sIII", b"SLQ7", size, total, len(offsets)) +
          code + struct.pack(f"<{len(offsets)}I", *offsets))
(out / "SL").mkdir(parents=True, exist_ok=True)
(out / "SL/ENGINE.BIN").write_bytes(packed)
words = struct.unpack(">8I", hashlib.sha256(packed).digest())
(out / "pair.inc").write_text(
    f"#define Q7_FILE {len(packed)}u\n#define Q7_IMAGE {size}u\n#define Q7_MEMORY {total}u\n"
    f"#define Q7_STORAGE {max(len(packed), total + 16)}u\n#define Q7_RELOCS {len(offsets)}u\n"
    "#define Q7_DIGEST {" + ", ".join(hex(w) + "u" for w in words) + "}\n",
    encoding="utf-8",
)
