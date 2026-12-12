"""EOS 30D reset to VxWorks task creation. Canon FAT code reads a RAM-only CF image."""
import ctypes
import struct

from unicorn import UC_HOOK_CODE
from unicorn.arm_const import UC_ARM_REG_CPSR, UC_ARM_REG_LR, UC_ARM_REG_R0
import bootloader_check as bl
import q7_card
import startup_lifecycle_emu as startup


FIR_SHA256 = "1108426ed538a4b23cacb259b5d63ae258ebaca6afd4f2f72774397249493722"


def from_fir(loader, fir):
    # The 30D file loader checks and decodes the official package in RAM.
    # Stop at its return. The updater entry point is never executed.
    name = "30D00106.FIR"
    u, stop, status, entry, _ = bl.load(loader, name, {name: fir}, board=0x80000234)
    assert (stop, status, entry) == ("RET", 0, bl.FILE_AT + 0x30)
    plain = bytes(u.mem_read(bl.FILE_AT, len(fir)))
    directory = bl.u32(plain, 0x28)
    damaged = fir[:-1] + bytes([fir[-1] ^ 1])
    _, end, rc, _, _ = bl.load(loader, name, {name: damaged}, board=0x80000234)
    assert (end, rc) == ("RET", 0xfffffffe), "bad FIR checksum accepted"
    print("REJECTED damaged FIR checksum")
    # The item table layout follows tools/fir_dissect.py.
    items = bl.u32(plain, directory + 4)
    for i in range(items):
        pos = directory + 0x18 + i * 0x28
        _, offset, size, label = struct.unpack_from("<3I28s", plain, pos)
        if label.split(b"\0", 1)[0] == b"MAIN_FIRMWARE":
            start = directory + offset
            assert start + size <= len(plain)
            print(f"PASS Canon FIR loader and directory, MAIN_FIRMWARE {size} B")
            return plain[start:start + size]
    raise ValueError("MAIN_FIRMWARE missing from FIR")


def reset(loader, disk):
    u = bl.machine(loader, stage2=False)
    # CF DMA and instruction fetches must see the same storage through both aliases.
    ram = ctypes.create_string_buffer(0x1000000)
    for base in (0, 0x10000000):
        u.mem_unmap(base, len(ram))
        u.mem_map_ptr(base, len(ram), 7, ctypes.addressof(ram))
    bl.put32(u, bl.FLAG_UPD, 0)
    bl.put32(u, bl.FLAG_BOOT, bl.ON)
    for offset in range(0, bl.S2_ROM, 4):
        # Unicorn's ARM946 has no TCM. The backing store is already mapped above.
        if (bl.u32(loader, offset) & 0x0FFF0F10) == 0x0E090F10:
            bl.put32(u, bl.BASE + offset, 0xE1A00000)

    log, modes, reads = [], [], []

    def sector(lba):
        assert 0 <= lba < len(disk) // 512, f"bad LBA {lba}"
        reads.append(lba)
        return disk[lba * 512:(lba + 1) * 512]

    def stage(uc, *_):
        modes.append(uc.reg_read(UC_ARM_REG_R0))

    u.hook_add(UC_HOOK_CODE, stage, begin=bl.S1_RUN_S2, end=bl.S1_RUN_S2)
    hooks = {**bl.text_hooks(log), **bl.cf_hooks(sector, log),
             bl.S1_IO_INIT: lambda _: None, bl.S1_PUTS: lambda _: None,
             bl.MAIN_FW: lambda _: "stock", bl.RAM_EXEC: lambda _: "autoload",
             bl.S1_MENU: lambda _: "uart", bl.S2_MENU: lambda _: "menu",
             bl.SCREEN: lambda _: "error-screen"}
    hooks[0x107CA4] = hooks[bl.CF_READ]  # asynchronous cluster read
    hooks[0x1097A0] = lambda uc: uc.reg_write(UC_ARM_REG_R0, 1)  # DMA completed
    hooks.update({a: lambda _: "unexpected write" for a in
                  (*bl.FLASH_PRIMS, bl.FLAG_WRITE, bl.CF_WRITE, *bl.CF_WRITE_LOW)})
    u.reg_write(UC_ARM_REG_CPSR, 0xD3)
    result = bl.run(u, bl.BASE, hooks, count=30_000_000)
    if result == "stock":
        assert modes == [1]
        return None
    assert result == "autoload" and modes == [1, 6], (
        result, modes, hex(u.reg_read(bl.UC_ARM_REG_PC)), reads[-16:], log[-8:])
    assert u.reg_read(UC_ARM_REG_LR) == bl.JUMP_RET
    assert u.reg_read(UC_ARM_REG_CPSR) & 0xDF == 0xD3
    payload = q7_card.read_file(disk, "AUTOEXEC.BIN")
    loaded = bytes(u.mem_read(bl.RAM_EXEC, len(payload)))
    assert loaded == payload, "bootloader loaded different AUTOEXEC bytes"
    return loaded, reads


def startup_ram(loader, rom, build):
    boot = (build / "AUTOEXEC.BIN").read_bytes()
    engine = (build / "SL/ENGINE.BIN").read_bytes()
    disk = q7_card.image(boot, engine)
    loaded, reads = reset(loader, disk)
    print(f"PASS reset, card detection, FAT16, {len(reads)} sectors, mode 6 -> {len(loaded)} B")
    bad = bytearray(disk)
    bad[q7_card.card.PART_START * 512 + 0x40] ^= 1
    assert reset(loader, bad) is None, "missing BOOTDISK marker accepted"
    print("REJECTED missing BOOTDISK marker (stock fallback)")
    syms = startup.read_syms(build / "boot/r78.syms")
    m, err = startup.payload_trace(rom, loaded, syms, bl.RAM_EXEC)
    assert not err and m.returned and not m.refused and not m.rom_writes, err
    assert m.kernel[:3] == (syms["sl_root"], startup.POOL_START, syms["_start"])
    assert m.calls == [("Startup", 25, 0x2000, startup.STARTUP),
                       ("SilverLantern", 30, 0x1000, syms["sl_task"])]
    m, err = startup.startup_trace(rom, m)
    assert not err and not m.rom_writes and [c[0] for c in m.calls] == ["ShootMain", "MainCtrl"]
    print("PASS AUTOEXEC relocation, usrInit, usrRoot, Startup, SilverLantern, ShootMain, MainCtrl")
    return bytes(m.u.mem_read(0, 0x180000)), q7_card.read_file(disk, "SL/ENGINE.BIN"), syms
