#!/usr/bin/env python3
"""Synthetic firmware lifecycle model for a persistent (bootflag) Silver Lantern install.

Standalone and host-only: mock NOR flash, mock CF card, simulated boot chain. It reads no
firmware image, names no patch location and touches no camera. The parameter-area layout
mirrors docs/CF_STARTUP_LOADING.md 2.3 and the recovery findings at 38ad36c
(docs/RECOVERY_ARCHITECTURE.md R1, R10-R13) as offsets, not addresses.

Covers normal startup, SL initialization failure, interrupted installation, stock
restoration, torn writes, missing recovery entries, stale journals and restorations that do
not succeed. Recovery is never assumed: the bootloader's behaviour is unknown (B-R1, B-R2),
so every scenario that depends on it runs against each `Boot` variant and reports the
outcome. Every unverified EOS 30D behaviour is tagged U<n> and listed in
docs/LIFECYCLE_MODEL.md.

Architectural requirement: Canon functionality is preserved in every state the documented
recovery steps reach. SL starts alongside Canon's firmware, never instead of it, and its init
gets no flash write access (SimulatedInterfaces).
GPLv2. Part of Silver Lantern.
"""
import zlib
from dataclasses import dataclass

MARKER = 0                      # Canon's update marker word (R1): 0 = boot main fw, ~0 = armed
FLAG = 4                        # bootflag word; same 8 KB sector and same page as MARKER
ZERO, ARMED = b"\0" * 4, b"\xff" * 4
FLAG_ON, FLAG_OFF = ARMED, ZERO  # erased NOR reads "enabled" (CF_STARTUP_LOADING 2.2)
SECTOR0 = 0x2000                # R10: bottom sectors are 8 KB; marker + bootflag sector
ADJ = 0x2000                    # board adjustment, per body, next sector (R10, FM15)
PARAM_SIZE = 0x10000            # sector 0, adjustment, UserSetting 0x4000+ (R6 correction)
PAGE, WORD, CHUNK = 256, 4, 512  # program granularity; one power tick per page, word or chunk
FW_VERSION = "1.0.6"
SL_MAGIC = b"SLBN"


def factory_param(body=0):
    """Synthetic per-body parameter area. Sector 0 beyond the two words holds per-body data
    whose content is unknown on the 30D (FM15); here it is filler that differs per body."""
    p = bytearray(PARAM_SIZE)
    p[8:SECTOR0] = bytes((i * 5 + 11 + body) & 0xFF for i in range(8, SECTOR0))
    p[ADJ:ADJ + 0x2000] = bytes((i * 7 + 3 + body) & 0xFF for i in range(0x2000))
    p[0x4000:] = bytes((i * 13 + 1) & 0x7F for i in range(PARAM_SIZE - 0x4000))
    return bytes(p)                 # MARKER = 0 (not armed), FLAG = 0 (off)


FACTORY_PARAM = factory_param()


class PowerLoss(Exception):
    pass


class Power:
    """Fails at the `fail_at`-th primitive step (0-based); None = never. `torn` chooses what
    the lost step leaves behind (U10): None = nothing; 'half' = half of it done; 'zero' =
    as 'half', except an erase leaves the block preprogrammed to 0x00 (AMD-style embedded
    erase stopped before the erase pulse). `erases` logs the step number of each erase."""
    def __init__(self, fail_at=None, torn=None):
        self.fail_at, self.torn, self.ticks, self.erases = fail_at, torn, 0, []

    def tick(self):
        if self.ticks == self.fail_at:
            raise PowerLoss(self.ticks)
        self.ticks += 1


class Flash:
    """Mock NOR: erase sets a whole block to 0xFF, program can only clear bits (AND). Neither
    reports status, as Canon's handler ignores it (R12). `stuck` cells (offset -> value) keep
    their value through every erase and program: a silent flash fault."""
    def __init__(self, data, block):
        self.mem, self.block, self.writable, self.stuck = bytearray(data), block, True, {}

    def read(self, off, n):
        return bytes(self.mem[off:off + n])

    def _op(self, power, off, new, torn):
        if not self.writable:
            raise PermissionError("flash write through a read-only interface")
        try:
            power.tick()
        except PowerLoss:
            if power.torn:
                self.mem[off:off + len(torn)] = torn
                self._pin()
            raise
        self.mem[off:off + len(new)] = new
        self._pin()

    def _pin(self):
        for off, v in self.stuck.items():
            self.mem[off] = v

    def erase(self, power, off):
        b, n = off - off % self.block, self.block
        power.erases.append(power.ticks)
        self._op(power, b, b"\xff" * n, bytes(n) if power.torn == "zero" else b"\xff" * (n // 2))

    def program(self, power, off, data):
        new = bytes(m & v for m, v in zip(self.mem[off:off + len(data)], data))
        self._op(power, off, new, new[:len(new) // 2])


class Card:
    def __init__(self, files=None):
        self.files, self.bootable, self.present = dict(files or {}), False, True

    def write(self, power, name, data):
        """Not atomic: power loss leaves a truncated file, torn mid-chunk if `torn` (U7)."""
        self.files[name] = b""
        for i in range(0, len(data), CHUNK):
            try:
                power.tick()
            except PowerLoss:
                if power.torn:
                    self.files[name] += data[i:i + CHUNK // 2]
                raise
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


STUB = pack(b"synthetic AUTOEXEC stub " * 64)    # what the bootloader runs from the card
SL_BIN = pack(b"synthetic SL application " * 200)
SL_FIR = pack(b"synthetic SL installer FIR " * 32)  # route A FIR; also the L2 recovery entry
CANON_FW = pack(b"synthetic Canon main firmware " * 256)


@dataclass(frozen=True)
class Policy:
    """Design choices. The defaults are the design; each False is a negative control."""
    journal: bool = True      # write the block's before/after images to the card before erase
    validate: bool = True     # stub checks SL.BIN's CRC before running it
    boot_marker: bool = True  # stub quarantines SL after an init that never finished
    order: str = "marker-first"  # marker word first, flag word last. Controls: 'ascending'
                                 # (Canon's order), 'page0-last' (the 9abd8ab design)
    verify: bool = True       # read the block back before the flag word is programmed
    stale_check: bool = True  # refuse a journal from another body or one Canon overtook


@dataclass(frozen=True)
class Boot:
    """Unverified bootloader behaviour (B-R1, B-R2). Tests run every variant in BOOTS.
    marker_first: an armed marker is acted on before the boot-disk flag is read.
    l2: what an armed marker does: 'fir' runs a FIR from the card (L2), 'hang' waits for an
    MPU answer that never comes (B-R2), 'none' = the marker is not read at all."""
    marker_first: bool = True
    l2: str = "fir"


BOOTS = (Boot(True, "fir"), Boot(False, "fir"), Boot(True, "hang"), Boot(False, "hang"),
         Boot(True, "none"))


class Camera:
    def __init__(self, block=SECTOR0, version=FW_VERSION, policy=Policy(), sl_init="ok",
                 boot=Boot(), body=0):
        self.flash = Flash(factory_param(body), block)
        self.expected = bytearray(self.flash.mem)    # oracle: what Canon's data should be
        self.main_fw = CANON_FW
        self.card = Card({"SL.FIR": SL_FIR})          # the user's card with the SL installer
        self.version, self.policy, self.sl_init, self.boot = version, policy, sl_init, boot

    def flag(self):
        return self.flash.read(FLAG, 4)

    def marker(self):
        return self.flash.read(MARKER, 4)

    def blk(self):
        return self.flash.read(0, self.flash.block)

    # --- simulated Canon firmware ----------------------------------------------------------
    def canon_intact(self):
        """Oracle: main firmware and every parameter byte except the marker and flag words
        as Canon left them."""
        p, f = self.flash.read(0, PARAM_SIZE), self.expected
        return self.main_fw == CANON_FW and p[FLAG + 4:] == f[FLAG + 4:]

    def canon_save_setting(self, off, data):
        """Canon's own run-time settings write. UserSetting is 0x4000+ (R6), outside sector 0;
        the main firmware erases sector 0 only in Enable/DisableBootDisk (R13)."""
        assert off >= 0x4000, "settings live in the ROM-manager regions"
        self.flash.mem[off:off + len(data)] = data
        self.expected[off:off + len(data)] = data

    def canon_boot(self):
        # U5: damaged per-body data or main firmware = a non-functional camera (conservative).
        return "canon" if self.canon_intact() else "canon-fault"

    def canon_fir_update(self, power, image=CANON_FW, fault=False):
        """Canon's flasher (R1, R2, R12): arm the marker by a sector-0 block copy, write the
        main firmware, clear the marker by a block copy. Status is never checked, so `fault`
        (a silent program fault) still clears the marker (FM9)."""
        canon_rmw(self, power, ARMED)
        self.main_fw = b""
        for i in range(0, len(image), CHUNK):
            power.tick()
            self.main_fw += image[i:i + CHUNK]
        if fault:
            self.main_fw = self.main_fw[:-1] + bytes([self.main_fw[-1] ^ 1])
        canon_rmw(self, power, ZERO)

    # --- boot chain ------------------------------------------------------------------------
    def power_on(self, power=None):
        """Returns 'canon', 'canon+sl', 'canon-fault', 'hang', or 'fir' (a FIR ran in update
        mode and asked for a power cycle)."""
        power = power or Power()
        armed = self.marker() != ZERO        # sibling: non-zero = main fw disabled (B-R1)
        # U1, U2: flag on + bootable card holding AUTOEXEC.BIN -> run it; otherwise no disk.
        disk = self.flag() == FLAG_ON and self.card.present and self.card.bootable \
            and "AUTOEXEC.BIN" in self.card.files
        if armed and self.boot.l2 != "none" and (self.boot.marker_first or not disk):
            return l2_entry(self, power)
        if disk:
            if self.card.files["AUTOEXEC.BIN"] != STUB:
                return "hang"   # U3: the bootloader runs whatever it loads, unvalidated
            return stub(self, power)
        return self.canon_boot()


def l2_entry(cam, power):
    """Bootloader update mode on an armed marker (L2: unverified, B-R1 and B-R2). Which FIR
    it loads is unknown; here Canon's, else SL's recovery entry, else none (U14)."""
    if cam.boot.l2 == "hang" or not cam.card.present:
        return "hang"
    if "CANON.FIR" in cam.card.files:
        cam.canon_fir_update(power)
    elif "SL.FIR" in cam.card.files:
        replay(cam, power)                 # the installer started by L2 only finishes a journal
    else:
        return "hang"
    return "fir"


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


# --- sector-0 block rewrites (EnableBootDisk/DisableBootDisk shape, CF_STARTUP_LOADING 2.2) -
def with_word(blk, off, word):
    return blk[:off] + word + blk[off + 4:]


def canon_rmw(cam, power, marker):
    """Canon's own block copy: ascending pages, no verify (R2, R12)."""
    img = with_word(cam.blk(), MARKER, marker)
    cam.flash.erase(power, 0)
    for p in range(0, cam.flash.block, PAGE):
        cam.flash.program(power, p, img[p:p + PAGE])


def rewrite_block(cam, power, image):
    """Erase the flag's block and program `image`. Design order: the marker word first, so
    the armed window is the erase alone; then the other pages; then the flag word last, after
    a read-back, so an unverified block never turns the boot-disk entry off. Returns False if
    the read-back differs (U6: needs an SL-owned program routine)."""
    n, order = cam.flash.block, cam.policy.order
    last = order == "marker-first"
    if last:
        steps = [(MARKER, WORD)] + [(p, PAGE) for p in range(PAGE, n, PAGE)] + \
            [(FLAG + 4, PAGE - FLAG - 4)]
    else:
        steps = [(p, PAGE) for p in range(0, n, PAGE)]
        if order == "page0-last":
            steps.append(steps.pop(0))
    cam.flash.erase(power, 0)
    for off, size in steps:
        cam.flash.program(power, off, image[off:off + size])
    if cam.policy.verify and with_word(cam.blk(), FLAG, image[FLAG:FLAG + 4]) != image:
        return False
    if last:
        cam.flash.program(power, FLAG, image[FLAG:FLAG + 4])
    return not cam.policy.verify or cam.blk() == image


def body_id(cam):
    """Per-body fingerprint: board adjustment, which no SL write touches (R10; U13)."""
    return zlib.crc32(cam.flash.read(ADJ, 0x2000)).to_bytes(4, "little")


def replay(cam, power):
    """Resolve the card journal before anything else touches the block. PENDING.TMP means the
    erase never started; PENDING.BIN means it may have. Returns 'none', 'done', 'stale',
    'replayed' or 'failed'. A failed or stale journal is kept, never deleted silently."""
    f = cam.card.files
    cam.card.delete(power, "PENDING.TMP")
    if "PENDING.BIN" not in f:
        return "none"
    j = unpack(f["PENDING.BIN"])
    n = cam.flash.block
    bid, pre, tgt = (j[:4], j[4:4 + n], j[4 + n:]) if j and len(j) == 4 + 2 * n else (None,) * 3
    cur = cam.blk()
    if cur == tgt:
        cam.card.delete(power, "PENDING.BIN")
        return "done"
    # Stale: another body's journal, or Canon armed the marker after our rewrite (R1): the
    # rest of the block is exactly as one of our images left it. Replaying would disarm it.
    if j is None or cam.policy.stale_check and (
            bid != body_id(cam) or
            cur[:4] == ARMED and cur[4:] in (pre[4:], tgt[4:])):
        cam.card.rename(power, "PENDING.BIN", "PENDING.OLD")
        return "stale"
    if not rewrite_block(cam, power, tgt):
        return "failed"
    cam.card.delete(power, "PENDING.BIN")
    return "replayed"


def set_flag(cam, power, flag):
    """Journal the before/after images, rewrite the block, drop the journal. Built from the
    current contents, so Canon's per-body data and marker are kept. Returns 'ok', 'failed'
    or 'refused' (a Canon update is pending: the marker is armed)."""
    if replay(cam, power) == "failed":
        return "failed"
    if cam.marker() != ZERO:
        return "refused"
    if cam.flag() == flag:
        return "ok"
    pre = cam.blk()
    want = with_word(pre, FLAG, flag)
    if cam.policy.journal:
        cam.card.write(power, "PENDING.TMP", pack(body_id(cam) + pre + want))
        cam.card.rename(power, "PENDING.TMP", "PENDING.BIN")   # commit: erase may start
    if not rewrite_block(cam, power, want):
        return "failed"
    cam.card.delete(power, "PENDING.BIN")
    return "ok"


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
    return set_flag(cam, power, FLAG_ON)


def uninstall(cam, power):
    """Idempotent. Marker first, then the flag, then the card is made non-bootable. If the
    flag could not be cleared and verified, the stub, journal and marker stay for a retry."""
    if "UNINSTALL" not in cam.card.files:
        cam.card.write(power, "UNINSTALL", b"1")
    r = set_flag(cam, power, FLAG_OFF)
    if r != "ok":
        return r
    if cam.card.bootable:
        cam.card.set_bootable(power, False)
    for n in ("AUTOEXEC.BIN", "SL.BIN", "SL.BAD", "BOOTING", "PENDING.OLD", "UNINSTALL"):
        cam.card.delete(power, n)
    return "ok"


def stub(cam, power):
    """AUTOEXEC.BIN: finish an interrupted flag rewrite or uninstall, guard SL init, and
    always hand over to Canon's firmware."""
    if replay(cam, power) == "failed":
        return cam.canon_boot()             # block not restored: shown, not hidden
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
def recover(cam, action, tries=4):
    """Battery pull and power on (up to `tries`, a FIR run in update mode counts as one);
    once Canon is up, rerun `action` from the FIR menu (L1) and power on again. Returns the
    final boot result, which may well not be a recovered camera."""
    for _ in range(tries):
        r = cam.power_on()
        if r not in ("hang", "fir"):
            break
    if r in ("canon", "canon+sl") and action is not None:
        action(cam, Power())
        r = cam.power_on()
    return r


def interrupted(mk, fn, torn=None):
    """Yield (step, camera) with power lost at every primitive step of `fn`."""
    p = Power()
    fn(mk(), p)
    for k in range(p.ticks):
        cam = mk()
        try:
            fn(cam, Power(k, torn))
        except PowerLoss:
            yield k, cam
        else:
            raise AssertionError("step %d did not lose power" % k)


def erase_step(mk, fn):
    """Step number of the first erase in `fn` (the start of the armed window)."""
    p = Power()
    fn(mk(), p)
    return p.erases[0]
