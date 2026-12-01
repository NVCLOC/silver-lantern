#!/usr/bin/env python3
"""Synthetic firmware lifecycle model for a persistent (bootflag) Silver Lantern install.

Standalone and host-only: mock NOR flash, mock CF card, simulated boot chain. It reads no
firmware image, names no patch location and touches no camera. The parameter-area layout
mirrors docs/CF_STARTUP_LOADING.md section 2.3 as offsets, not addresses.

Covers normal startup, SL initialization failure, interrupted installation and stock
restoration. Every unverified EOS 30D behaviour the model relies on is tagged U<n> here and
listed in docs/LIFECYCLE_MODEL.md.

Architectural requirement: Canon functionality is preserved in every state the documented
recovery steps reach. SL starts alongside Canon's firmware, never instead of it, and its init
gets no flash write access (SimulatedInterfaces).
GPLv2. Part of Silver Lantern.
"""
import zlib
from dataclasses import dataclass

FLAG_ON = b"\xff\xff\xff\xff"   # erased NOR reads as "enabled" (CF_STARTUP_LOADING 2.2)
FLAG_OFF = b"\x00\x00\x00\x00"
FLAG = 4                        # flag word offset; the flag's erase block starts at 0
ADJ = 0x2000                    # board adjustment data (2.3)
PARAM_SIZE = 0x10000            # 8K/8K/16K/32K parameter area (2.3)
PAGE = 256                      # program granularity; one power tick per page
CHUNK = 512                     # card write granularity; one power tick per chunk
FW_VERSION = "1.0.6"
SL_MAGIC = b"SLBN"


def _factory_param():
    p = bytearray(b"\xff" * PARAM_SIZE)
    p[FLAG:FLAG + 4] = FLAG_OFF
    p[ADJ:ADJ + 0x2000] = bytes((i * 7 + 3) & 0xFF for i in range(0x2000))
    p[0x4000:] = bytes((i * 13 + 1) & 0x7F for i in range(PARAM_SIZE - 0x4000))
    return bytes(p)


FACTORY_PARAM = _factory_param()


class PowerLoss(Exception):
    pass


class Power:
    """Fails at the `fail_at`-th primitive step (0-based); None = never."""
    def __init__(self, fail_at=None):
        self.fail_at, self.ticks = fail_at, 0

    def tick(self):
        if self.ticks == self.fail_at:
            raise PowerLoss(self.ticks)
        self.ticks += 1


class Flash:
    """Mock NOR: erase sets a whole block to 0xFF, program can only clear bits (AND).
    shortcut: a page is programmed whole or not at all; torn pages are not modelled."""
    def __init__(self, data, block):
        self.mem, self.block, self.writable = bytearray(data), block, True

    def read(self, off, n):
        return bytes(self.mem[off:off + n])

    def _check(self):
        if not self.writable:
            raise PermissionError("flash write through a read-only interface")

    def erase(self, power, off):
        self._check()
        power.tick()
        b = off - off % self.block
        self.mem[b:b + self.block] = b"\xff" * self.block

    def program(self, power, off, data):
        self._check()
        power.tick()
        for i, v in enumerate(data):
            self.mem[off + i] &= v


class Card:
    def __init__(self):
        self.files, self.bootable, self.present = {}, False, True

    def write(self, power, name, data):
        """Not atomic: power loss leaves a truncated file (U7)."""
        self.files[name] = b""
        for i in range(0, len(data), CHUNK):
            power.tick()
            self.files[name] += data[i:i + CHUNK]

    def rename(self, power, src, dst):
        power.tick()   # one directory-entry update, treated as atomic (U7)
        self.files[dst] = self.files.pop(src)

    def delete(self, power, name):
        if name in self.files:
            power.tick()
            del self.files[name]

    def set_bootable(self, power, on):
        power.tick()
        self.bootable = on


def pack(payload):
    """SL container: magic, length, CRC32, payload."""
    return SL_MAGIC + len(payload).to_bytes(4, "little") + \
        zlib.crc32(payload).to_bytes(4, "little") + payload


def unpack(blob):
    if not blob or len(blob) < 12 or blob[:4] != SL_MAGIC:
        return None
    n, crc, p = int.from_bytes(blob[4:8], "little"), int.from_bytes(blob[8:12], "little"), blob[12:]
    return p if len(p) == n and zlib.crc32(p) == crc else None


STUB = pack(b"synthetic AUTOEXEC stub " * 64)    # what the bootloader runs
SL_BIN = pack(b"synthetic SL application " * 200)
CANON_FW = pack(b"synthetic Canon main firmware " * 256)


@dataclass(frozen=True)
class Policy:
    """Design choices. The defaults are the design; each False is a negative control."""
    journal: bool = True      # write the block's new image to the card before each erase
    validate: bool = True     # stub checks SL.BIN's CRC before running it
    boot_marker: bool = True  # stub quarantines SL after an init that never finished
    flag_last: bool = True    # program the flag's page last when rewriting the block


class Camera:
    def __init__(self, block=0x2000, version=FW_VERSION, policy=Policy(), sl_init="ok"):
        self.flash = Flash(FACTORY_PARAM, block)
        self.expected = bytearray(FACTORY_PARAM)   # oracle: what Canon's data should be
        self.main_fw = CANON_FW
        self.card = Card()
        self.version, self.policy, self.sl_init = version, policy, sl_init

    def flag(self):
        return self.flash.read(FLAG, 4)

    def blk(self):
        return self.flash.read(0, self.flash.block)

    # --- simulated Canon firmware ----------------------------------------------------------
    def canon_intact(self):
        """Oracle: main firmware and every parameter byte except the flag word as Canon left
        them."""
        p, f = self.flash.read(0, PARAM_SIZE), self.expected
        return self.main_fw == CANON_FW and p[:FLAG] == f[:FLAG] and p[FLAG + 4:] == f[FLAG + 4:]

    def canon_save_setting(self, off, data):
        """Canon's own run-time settings write (U9: it keeps the flag word as found)."""
        assert off >= 0x4000, "settings live in the ROM-manager regions"
        self.flash.mem[off:off + len(data)] = data
        self.expected[off:off + len(data)] = data

    def canon_boot(self):
        # U5: damaged adjustment data or main firmware = a non-functional camera (conservative).
        return "canon" if self.canon_intact() else "canon-fault"

    def canon_fir_update(self, power, image=CANON_FW):
        """Official update: rewrites the main firmware only, never the flag block (2.4)."""
        self.main_fw = b""
        for i in range(0, len(image), CHUNK):
            power.tick()
            self.main_fw += image[i:i + CHUNK]

    # --- boot chain ------------------------------------------------------------------------
    def power_on(self, power=None):
        power = power or Power()
        # U1, U2: flag on + bootable card holding AUTOEXEC.BIN -> run it; otherwise stock.
        if self.flag() == FLAG_ON and self.card.present and self.card.bootable \
                and "AUTOEXEC.BIN" in self.card.files:
            if self.card.files["AUTOEXEC.BIN"] != STUB:
                return "hang"   # U3: the bootloader runs whatever it loads, unvalidated
            return stub(self, power)
        return self.canon_boot()


class SimulatedInterfaces:
    """What SL init receives: read-only flash, the card, Canon state. No flash writes."""
    def __init__(self, cam):
        self.cam = cam

    def __enter__(self):
        self.cam.flash.writable = False
        return self

    def __exit__(self, *exc):
        self.cam.flash.writable = True


def run_sl_init(cam):
    with SimulatedInterfaces(cam) as io:
        if cam.sl_init in ("hang", "error"):
            return cam.sl_init
        if cam.sl_init == "flash-write":   # a buggy SL trying to persist something
            try:
                io.cam.flash.erase(Power(), FLAG)
            except PermissionError:
                return "error"
        return "ok"


# --- flag block rewrite (EnableBootDisk/DisableBootDisk shape, CF_STARTUP_LOADING 2.2) -----
def rewrite_block(cam, power, image):
    """Erase the flag's block and program `image` back page by page. flag_last=False is plain
    ascending order: the order Canon's own routine uses is unknown (U6)."""
    pages = list(range(0, cam.flash.block, PAGE))
    if cam.policy.flag_last:
        pages.append(pages.pop(pages.index(FLAG - FLAG % PAGE)))
    cam.flash.erase(power, 0)
    for p in pages:
        cam.flash.program(power, p, image[p:p + PAGE])


def with_flag(blk, flag):
    return blk[:FLAG] + flag + blk[FLAG + 4:]


def replay(cam, power):
    """Finish a flag-block rewrite that lost power, from the card journal. The flag page is
    programmed last, so an unfinished rewrite still reads the erased value (ON)."""
    if "PENDING.BIN" not in cam.card.files:
        return
    img = unpack(cam.card.files["PENDING.BIN"])
    # img None: power was lost while the journal was written, before any erase
    if img is not None and cam.flag() == FLAG_ON and cam.blk() != img:
        rewrite_block(cam, power, img)
    cam.card.delete(power, "PENDING.BIN")


def set_flag(cam, power, flag):
    """Journal the new block image (current contents, so Canon's latest settings are kept),
    rewrite the block, drop the journal."""
    replay(cam, power)
    if cam.flag() == flag:
        return
    want = with_flag(cam.blk(), flag)
    if cam.policy.journal:
        cam.card.write(power, "PENDING.BIN", pack(want))
    rewrite_block(cam, power, want)
    cam.card.delete(power, "PENDING.BIN")


def put(cam, power, name, data):
    if cam.card.files.get(name) != data:
        cam.card.write(power, name, data)


# --- install / uninstall (run from a volatile FIR, route A) --------------------------------
def install(cam, power):
    """Idempotent; rerun after any interruption. Card files first, flag last."""
    if cam.version != FW_VERSION:
        raise RuntimeError("refused: firmware %s is not %s" % (cam.version, FW_VERSION))
    put(cam, power, "SL.BIN", SL_BIN)
    put(cam, power, "AUTOEXEC.BIN", STUB)
    if not cam.card.bootable:
        cam.card.set_bootable(power, True)
    set_flag(cam, power, FLAG_ON)


def uninstall(cam, power):
    """Idempotent. Marker first, then the flag, then the card is made non-bootable."""
    if "UNINSTALL" not in cam.card.files:
        cam.card.write(power, "UNINSTALL", b"1")
    set_flag(cam, power, FLAG_OFF)
    if cam.card.bootable:
        cam.card.set_bootable(power, False)
    for n in ("AUTOEXEC.BIN", "SL.BIN", "SL.BAD", "BOOTING", "UNINSTALL"):
        cam.card.delete(power, n)


def stub(cam, power):
    """AUTOEXEC.BIN: finish an interrupted flag rewrite or uninstall, guard SL init, and
    always hand over to Canon's firmware."""
    replay(cam, power)
    if "UNINSTALL" in cam.card.files:
        uninstall(cam, power)
        return cam.canon_boot()
    if cam.canon_boot() != "canon":
        return "canon-fault"
    if cam.policy.boot_marker and "BOOTING" in cam.card.files:
        if "SL.BIN" in cam.card.files:      # last init never finished: quarantine SL
            cam.card.rename(power, "SL.BIN", "SL.BAD")
        cam.card.delete(power, "BOOTING")
        return "canon"
    sl = cam.card.files.get("SL.BIN")
    if cam.policy.validate and unpack(sl) is None:
        return "canon"
    if unpack(sl) is None:
        return "hang"                       # an unvalidated, damaged image was run
    if cam.policy.boot_marker:
        cam.card.write(power, "BOOTING", b"1")
    r = run_sl_init(cam)
    if r == "hang":
        return "hang"
    cam.card.delete(power, "BOOTING")
    return "canon+sl" if r == "ok" else "canon"


# --- recovery as the operator would do it --------------------------------------------------
def recover(cam, action, tries=3):
    """Battery pull and power on (up to `tries`); once Canon is up, rerun `action` from the
    FIR menu and power on again. Returns the final boot result."""
    for _ in range(tries):
        r = cam.power_on()
        if r != "hang":
            break
    if r in ("canon", "canon+sl") and action is not None:
        action(cam, Power())
        r = cam.power_on()
    return r


def interrupted(mk, fn):
    """Yield (step, camera) with power lost at every primitive step of `fn`."""
    p = Power()
    fn(mk(), p)
    for k in range(p.ticks):
        cam = mk()
        try:
            fn(cam, Power(k))
        except PowerLoss:
            yield k, cam
        else:
            raise AssertionError("step %d did not lose power" % k)
