"""Run the offline 30D boot and Live View model. See docs/EMULATOR_30D.md."""
import argparse
import hashlib
import json
import mmap
import os
from pathlib import Path
import signal
import struct
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(HERE.parent))
from eos30d.boot import FIR_SHA256, from_fir, startup_ram, bl
from r78.fixture import ROM_HASH
from eos30d import display
from eos30d.scene import coast

COUNT = 24
STRIDE = 1080
FRAME = STRIDE * 240
TRACE = 0xb00000
FIELDS = ("done stage fault mode frames file_bytes starts stops raised lowered "
          "last_task last_act status wakeups last_plane fallback samples request").split()


def checked(path, digest):
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError(f"{path.name} does not match EOS 30D 1.0.6")
    return data


def compile_vm(tmp, symbols, engine, diagnostic=False):
    defs = dict(RESIDENT=symbols["S"], STEP_ADDR=symbols["sl_r78_30d_step"],
                OBSERVER=symbols["observe_command"], CONTROLLER=symbols["menu_controller"],
                MOD_LEN=len(engine), NFRAMES=COUNT, DIAGNOSTIC=int(diagnostic))
    (tmp / "symbols.h").write_text("".join(f"#define {k} {v:#x}u\n" for k, v in defs.items()))
    script = tmp / "vm.ld"
    script.write_text("""ENTRY(_start)
SECTIONS {
  . = 0x400000;
  .text : { *(.entry) *(.text*) }
  .rodata : { *(.rodata*) }
  .data : { *(.data*) }
  .bss : { *(.bss*) }
  ASSERT(. < 0x500000, "VM overlaps page table")
}
""")
    vm = tmp / "vm.elf"
    subprocess.run(["arm-none-eabi-gcc", "-mcpu=arm926ej-s", "-marm", "-O2", "-ffreestanding",
                    "-fno-delete-null-pointer-checks", "-fno-builtin", "-ffunction-sections",
                    "-Wall", "-Wextra", "-Werror", "-nostdlib", "-Wl,--gc-sections",
                    "-Ipayload/q7", "-I", tmp, "-T", script, HERE / "machine.c",
                    "arm_alpha/freestanding/ft_libc.c", "-lgcc", "-o", vm],
                   cwd=ROOT, timeout=30, check=True)
    return vm


def operate(proc, mem, panel):
    # QCD back to Live View, SET, QCD forward twice, SET, JUMP. Cancel then retry.
    commands = iter([0x82c, 0x812, 0x82b, 0x82b, 0x812, 0x810, 1, 2])
    deadline = time.monotonic() + 10
    while not mem[TRACE] and proc.poll() is None and time.monotonic() < deadline:
        phase = mem[TRACE+0x100]
        if not phase:
            time.sleep(.002)
            continue
        if panel:
            proc.send_signal(signal.SIGSTOP)
            try:
                cmd = panel(phase, mem)
            finally:
                proc.send_signal(signal.SIGCONT)
            deadline = time.monotonic() + 10
        else:
            cmd = next(commands) if phase != 3 else 0
        struct.pack_into("<I", mem, TRACE+0x104, cmd)
        mem[TRACE+0x100] = 0
    if not panel and mem[TRACE] and not struct.unpack_from("<I", mem, TRACE+8)[0]:
        assert next(commands, None) is None


def execute(tmp, vm, rom, ram, engine, sensor, mode, panel=None):
    # Private shared memory for the virtual bus. No semihosting, disk, or network devices.
    backing = tmp / "ram"
    with backing.open("w+b") as file:
        file.truncate(64 << 20)
        with mmap.mmap(file.fileno(), 0) as mem:
            for addr, data in ((0, ram), (0x3010000, rom), (0x800000, engine), (0x2000000, sensor)):
                mem[addr:addr + len(data)] = data
            struct.pack_into("<I", mem, TRACE + 12, mode)
            cmd = ["qemu-system-arm", "-M", "none,memory-backend=bus", "-m", "64M",
                   "-cpu", "arm926", "-display", "none", "-nodefaults", "-nic", "none",
                   "-object", f"memory-backend-file,id=bus,size=64M,mem-path={backing},share=on",
                   "-device", f"loader,file={vm},cpu-num=0", "-monitor", "stdio"]
            with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
                try:
                    operate(proc, mem, panel)
                    out, _ = proc.communicate(b"quit\n", timeout=3)
                finally:
                    if proc.poll() is None:
                        proc.kill()
                        proc.wait()
            info = dict(zip(FIELDS, struct.unpack_from("<18I", mem, TRACE), strict=True))
            if not info["done"] or info["fault"] or proc.returncode:
                print({k: hex(v) for k, v in info.items()})
                raise RuntimeError(f"QEMU failure (line or trap LR {info['fault']:#x}) {out[-100:]}")
            rec = mem[0x900000:0x900000 + info["file_bytes"]]
            lcd = mem[0x3400000:0x3400000 + FRAME * info["frames"]]
            menu = mem[0x720000:0x720000 + 86464]
            if mode == 0:
                info["lamp"] = [list(mem[i:i+32]) for i in range(TRACE+512, TRACE+640, 32)]
            return info, rec, lcd, menu


# Name, expected LCD commits, LVPRB result, saved planes, expected outcome.
CASES = (
    ("Moving scene", COUNT, 4, 2, "Two matching planes"),
    ("Cleaning lock lost", 0, 1, 0, "Start withheld"),
    ("Readout error", 0, 5, 0, "No frame despite 0x400"),
    ("Shutter half-press", 1, 6, 1, "Stopped early"),
    ("Frozen display", 1, 5, 1, "Second slot missing"),
    ("Invalid LCD pointer", COUNT, 5, 0, "Pointer rejected"),
    ("Deferred start", 0, 2, 0, "Pending start cancelled"),
    ("Old IFControl sender", 0, None, 0, "Race reproduced"),
    ("Power loss", 1, None, 0, "No card writes"),
    ("MENU", 1, 6, 1, "Stopped early"),
    ("PLAY", 1, 6, 1, "Stopped early"),
    ("Existing session", 0, None, 0, "Left untouched"),
)


def verify(mode, info, rec, lcd):
    name, count, result, planes, outcome = CASES[mode]
    assert info["mode"] == mode and info["frames"] == count, info
    assert info["raised"] == 1 and info["lowered"] == int(mode != 7)
    assert info["stage"] == (4 if mode == 7 else 6)
    assert info["starts"] == info["stops"] == int(mode not in (1, 11))
    assert info["fallback"] == int(mode == 7)
    assert info["status"] == {8: 0x108, 11: 0x107}.get(mode, 0)
    if result is None:
        assert not rec
    else:
        head = struct.unpack_from("<73I", rec)
        assert head[:3] == (0x31564c53, 2, result), head
        assert head[7:9] == (0x1098aa8 if planes else 0, planes * FRAME)
        assert rec[292:] == lcd[:planes*FRAME], "probe disagrees with LCD"
        assert head[57] == 2, head[57:]
        if mode not in (1, 6):
            assert head[41] == 0x400 and head[50] == 0x1000000
        if mode == 6:
            assert head[41] == 0x200
        if mode == 0:
            assert head[46] == 1 and head[5] - head[3] >= 1500
    if count > 1:
        assert len({lcd[i:i+FRAME] for i in range(0, len(lcd), FRAME)}) == count, "static LCD"
    print(f"PASS {name} | {count} frame{'s' if count != 1 else ''} | {len(rec)} bytes | {outcome}")
    return dict(name=name, outcome=outcome, result=result, planes=planes, **info)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def main():
    if not __debug__:
        raise SystemExit("Assertions must be enabled")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--loader", type=Path, default=Path(bl.DEFAULTS["image"]))
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--fir", type=Path, default=Path(bl.DEFAULTS["fir"]))
    source.add_argument("--rom", type=Path, help="use the extracted MAIN_FIRMWARE image")
    parser.add_argument("--out", type=Path, default=ROOT / "dist/virtual-30d")
    parser.add_argument("--interactive", action="store_true", help="operate QEMU using a Tk window after tests")
    args = parser.parse_args()
    loader = checked(args.loader, bl.IMAGE_SHA256)
    if args.rom:
        rom = checked(args.rom, ROM_HASH)
    else:
        rom = from_fir(loader, checked(args.fir, FIR_SHA256))
        if sha(rom) != ROM_HASH:
            raise ValueError("unexpected MAIN_FIRMWARE digest")
    with tempfile.TemporaryDirectory(prefix="eos30d-") as work:
        tmp = Path(work)
        build = tmp / "build"
        env = {k: v for k, v in os.environ.items()
               if k not in ("Q7_TEST_UNIT", "Q8_MUTANT", "R78_TEST_SOURCE", "SL_LV_DIAG", "CROSS")}
        subprocess.run(["bash", "payload/q7/build.sh"], cwd=ROOT, check=True,
                       timeout=90, env=dict(env, OUT=str(build)))
        ram, engine, syms = startup_ram(loader, rom, build)
        vm = compile_vm(tmp, syms, engine)
        sensor = b"".join(coast(COUNT))
        print(f"ENGINE.BIN {len(engine)} B, resident ends at {syms['_bss_end']:#x}")
        cases = []
        for mode in range(len(CASES)):
            info, rec, lcd, menu = execute(tmp, vm, rom, ram, engine, sensor, mode)
            cases.append(verify(mode, info, rec, lcd))
            if mode == 0:
                capture, overlay, record = lcd, menu, rec

        # An alternating pair of black frames must fail the motion check.
        black, blank_rec, blank_lcd, _ = execute(tmp, vm, rom, ram, engine, bytes(len(sensor)), 0)
        assert not any(blank_lcd)
        try:
            verify(0, black, blank_rec, blank_lcd)
        except AssertionError as e:
            if str(e) != "static LCD":
                raise
            print("REJECTED static sensor (slots alternate but every frame is black)")
        else:
            raise AssertionError("accepted a black scene")

        hashes = {"AUTOEXEC.BIN": sha((build / "AUTOEXEC.BIN").read_bytes()),
                  "ENGINE.BIN": sha(engine), "vm.elf": sha(vm.read_bytes()),
                  "lcd": sha(capture), "virtual-lv.bin": sha(record)}
        # Repeat the full boot with the diagnostic resident and the same ENGINE.BIN.
        diag = tmp / "diagnostic"
        subprocess.run(["bash", "payload/r78/build.sh"], cwd=ROOT, check=True, timeout=60,
                       env=dict(env, OUT=str(diag/"boot"), Q7_PAIR_DIR=str(build), SL_LV_DIAG="1"))
        (diag / "AUTOEXEC.BIN").symlink_to(diag / "boot/r78.bin")
        (diag / "SL").symlink_to(build / "SL")
        diag_ram, module, symbols = startup_ram(loader, rom, diag)
        diag_vm = compile_vm(diag, symbols, module, diagnostic=True)
        info, rec, lcd, _ = execute(diag, diag_vm, rom, diag_ram, module, sensor, 0)
        assert module == engine and lcd == capture
        assert not any(map(any, cases[0]["lamp"]))
        pulses = [sum(on and not row[i-1] for i, on in enumerate(row)) for row in info["lamp"]]
        assert pulses == [1, 2, 3, 4], pulses
        diagnostic = verify(0, info, rec, lcd)
        cases.append(dict(diagnostic, name="CF lamp diagnostic", outcome="1, 2, 3 and 4 pulses"))
        print("PASS virtual CF lamp", pulses)
        hashes["diagnostic.AUTOEXEC.BIN"] = sha((diag/"AUTOEXEC.BIN").read_bytes())
        hashes["diagnostic.vm.elf"] = sha(diag_vm.read_bytes())
        for name, digest in hashes.items():
            print(f"{digest}  {name}")
        report = dict(model="30D 1.0.6", synthetic_sensor=True, sha256=hashes, cases=cases,
                      loader=bl.IMAGE_SHA256, firmware=ROM_HASH, fir=None if args.rom else FIR_SHA256)
        args.out.mkdir(parents=True, exist_ok=True)
        frames = [display.lcd(capture[i:i+FRAME]) for i in range(0, len(capture), FRAME)]
        display.replay(args.out / "replay.html", frames, overlay, sensor, cases)
        (args.out / "virtual-lv.bin").write_bytes(record)
        (args.out / "report.json").write_text(json.dumps(report, indent=2) + "\n")
        print(args.out / "replay.html")
        if args.interactive:
            from eos30d.panel import Panel
            panel = Panel(COUNT, FRAME)
            try:
                while True:
                    info, rec, lcd, _ = execute(tmp, vm, rom, ram, engine, sensor, 0, panel)
                    verify(0, info, rec, lcd)
                    panel.finished()
            finally:
                panel.root.destroy()


if __name__ == "__main__":
    main()
