"""R-78 Unicorn verification scenarios."""
from r78.fixture import *

LV_LOCK, LV_PARAM, LV_BUF = 0x1CA4, 0xFF98, 0x01800000
LVP_HEAD = 12 + 16 * 4 * 4 + 4 * 4 + 4 * 2      # q8_lvp_head (payload/q7/lvprobe.h)
LVP_MAGIC, LVP_NOT_CLEANING, LVP_LIVE = 0x31564C53, 1, 4


def _lvp_head(data):
    w = struct.unpack("<%dI" % (LVP_HEAD // 4), data[:LVP_HEAD])
    return {"magic": w[0], "version": w[1], "result": w[2], "buffer": w[7], "dumped": w[8],
            "before": w[9:25], "settled": w[25:41], "live": w[41:57], "after": w[57:73]}


def lv_probe_session(rom, built):
    """E1 (docs/LIVE_VIEW_PLAN_30D.md): "Live View test" on the Live View page arms
    q7_ui_state.lv_probe. With no panel, the resident runs the module's develop entry once
    when MainCtrl's GUI-lock flag [0x1CA4] is set (Canon's sensor-cleaning OK is its only
    requester). The cleaning turns the display off: the real 0xFF8496F4 (DisableTurnOnDisplay,
    called by 0xFF81CD00 while [0x1CA4] is set) sets [0x8E78], which blocked the first camera
    run's card lock while it was gated on Canon's screen state. The module posts Canon's
    own act 0x83 through the real IFControl, then act 0x84, recording A:/SL/LVPRB00.BIN.
    MainCtrl's answer is a MODEL here (a FIFO of acts: 0x83 gives state 0x400 and a buffer at
    [0xFFA4], 0x84 gives state 2). Canon's act handlers, the memory suite, the MPU and the
    sensor are not run, so this is [EMU] evidence of the probe's control flow only, never of
    Live View on the camera. Modes: "live"; "cancelled" (the lock drops during the 1.5 s
    settle: no act); "delayed" (MainCtrl handles the start only when the stop arrives: the stop
    is still posted, after it); "refused" (state 8: no stop); "lost", "stat_lost" and
    "write_lost" (Canon takes the card at the create, during the free-name stat, or with a
    failed write: no further card call, the stop is still posted)."""
    for mode in ("live", "cancelled", "delayed", "refused", "lost", "stat_lost", "write_lost"):
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        pattern = bytes((i * 7 + (i >> 9)) & 0xFF for i in range(0x100000))
        # The fixture already maps cached RAM to 32 MiB; Canon's frames sit at LV_BUF and,
        # as on DIGIC II, read the same through the uncached alias the probe uses.
        m.u.mem_write(LV_BUF, pattern)
        m.u.mem_map(LV_BUF | 0x10000000, 0x100000)
        m.u.mem_write(LV_BUF | 0x10000000, pattern)
        posts, delays, queued = [], [], []

        def handle(cls):                     # model of MainCtrl handling one act, in order
            if cls == 0x83:
                if mode == "refused":
                    m.wr(MAIN_STATE, 8)
                else:
                    m.wr(MAIN_STATE, 0x400)
                    m.wr(LV_PARAM + 12, LV_BUF)
            elif cls == 0x84 and m.rd(MAIN_STATE) & 0x600:
                m.wr(MAIN_STATE, 2)

        def main_post(cls, copy):
            n = m.u.mem_read(copy, 1)[0]
            posts.append((cls, bytes(m.u.mem_read(copy + 1, n)), copy))
            queued.append(cls)
            if mode != "delayed" or cls == 0x84:
                while queued:
                    handle(queued.pop(0))

        loop = f.symbols["sl_task"] & ~1
        loop_end = min(a & ~1 for a in f.symbols.values() if a & ~1 > loop)

        def delay(ticks):
            if loop <= f.sleep_lr < loop_end:    # sl_task, up to the next symbol
                return False                 # sl_task's yield between steps
            if not 0x200000 <= f.sleep_lr < 0x400000:
                return True                  # q7_check's cooperative yield inside the job
            delays.append(ticks)
            if mode == "cancelled" and ticks == 150:
                m.wr(LV_LOCK, 0)             # owner cancels the cleaning during the settle
            return True

        def lose():                          # Canon 0xFF812570: CfProtectOn + [0x1BEC]++
            m.u.mem_write(0x1BEC, bytes([(m.u.mem_read(0x1BEC, 1)[0] + 1) & 0xFF]))
            m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) & ~1)
            f.card_lost = True

        def on_create(path):
            if mode == "lost":
                lose()

        def stat(mm):
            path, rc = f._cstr(f.reg(UC_ARM_REG_R0)), f._fio_stat(mm)
            if mode == "stat_lost" and "LVPRB" in path:
                lose()
            return rc

        def write(mm):
            if mode != "write_lost":
                return f._fio_write(mm)
            f._card_call("write")
            lose()
            return 0xFFFFFFFF                # the write failed as Canon took the card

        f.on_main_post, f.on_delay, f.on_create = main_post, delay, on_create
        m.stubs[0xFFB4A268], m.stubs[0xFFB46C5C] = stat, write
        lamp = lamp_stubs(f)                 # called only by the SL_LV_DIAG build
        f.install()
        s = f.symbols["S"]
        lv_probe = s + S_DIAG + 0x53
        # Disarmed: the cleaning lock alone loads nothing and touches no card.
        m.wr(LV_LOCK, 1)
        f.card_log.clear()
        for _ in range(3):
            f.step()
        assert not f.card_log and not posts and m.rd(heap + 0x20) == baseline, \
            "the GUI lock alone started the probe"
        m.wr(LV_LOCK, 0)

        # Arm on the Live View page: row 3 shows LV TEST OFF, SET arms it.
        f.press_jump()
        f.step()
        open_tile(f, T_LIVE_VIEW)
        f.step()
        assert_panel(f.frame(), tab=None, page=True)
        assert m.u.mem_read(lv_probe, 1) == b"\x00", "Live View test armed at first open"
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)
        f.step()
        assert focused_row(f.frame(), PANEL_ROW + 74, "LV TEST"), "Live View test row not focused"
        value = decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
        assert value == "OFF", f"Live View test shows {value!r} before SET"
        f.send(CMD_SET)
        f.step()
        value = decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 150, 5, paper=INK, ink=PAPER)
        assert value == "ARMED", f"SET left Live View test showing {value!r}"
        assert m.u.mem_read(lv_probe, 1) == b"\x01", "SET did not arm the Live View test"
        f.send(CMD_MENU)
        f.step()
        if os.environ.get("SL_LV_DIAG"):     # the diagnostic build leaves Canon's Menu up
            assert m.rd(s) == 0 and m.rd(GUI_MODE) == 2, "panel left open"
        else:
            assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "panel left open"
        f.card_log.clear()
        for _ in range(3):                   # armed, no cleaning: nothing happens
            f.step()
        assert not f.card_log and not posts and m.u.mem_read(lv_probe, 1) == b"\x01", \
            "the armed probe ran without Canon's sensor-cleaning lock"

        # Canon's sensor-cleaning OK: GUI mode 0x13 sets the lock and 0xFF81CD00 turns the
        # display off (the real 0xFF8496F4 sets [0x8E78]; the LCD went dark on the camera).
        m.wr(GUI_MODE, 0x13)
        m.wr(LV_LOCK, 1)
        m.call(0xFF8496F4)                   # [DISPPOW] DisableTurnOnDisplay
        m.call(0xFF8497E4)                   # RequestTurnOffDisplay
        m.wr(0x8D68, 0)
        assert m.rd(0x8E78) == 1, "DisableTurnOnDisplay did not set [0x8E78]"
        f.step()
        assert m.u.mem_read(lv_probe, 1) == b"\x00", "the probe stayed armed"
        code = m.rd(s + S_DEV_CODE)
        data = f.card.get("A:/SL/LVPRB00.BIN")
        assert (data is None) == (mode == "stat_lost"), f"{mode}: record {sorted(f.card)}"
        acts = [(c, d) for c, d, _ in posts]
        start, stop = (0x83, bytes((1, 0, 0x60, 0))), (0x84, b"\0")
        assert mode != "cancelled" or not acts, f"cancelled cleaning still posted {posts}"
        if mode in ("live", "delayed", "lost", "stat_lost", "write_lost"):
            assert acts == [start, stop], f"{mode}: MainCtrl acts {posts}"
            assert m.rd(MAIN_STATE) == 2, f"{mode}: Live View left running"
        if mode == "live":
            assert code == 0, f"probe returned {code:#x}"
            assert len(data) == 2 * LVP_HEAD + 0x100000, f"record is {len(data)} B"
            first, final = _lvp_head(data), _lvp_head(data[-LVP_HEAD:])
            assert data[LVP_HEAD:LVP_HEAD + 0x100000] == pattern, "dump is not Canon's buffer"
            assert first["after"] == (0,) * 16 and final["after"][0] == 2, "stop not recorded"
            for h in (first, final):
                assert (h["magic"], h["version"], h["result"]) == (LVP_MAGIC, 1, LVP_LIVE), h
                assert (h["buffer"], h["dumped"]) == (LV_BUF, 0x100000), h
                assert h["settled"][2] == 1 and h["live"][0] == 0x400 and h["live"][9] == LV_BUF
            assert delays[:1] == [150] and 100 in delays, f"probe waits {delays}"
        elif mode in ("lost", "stat_lost", "write_lost"):
            last = {"lost": "creat", "stat_lost": "stat", "write_lost": "write"}[mode]
            assert code == 0x108, f"{mode}: lost session returned {code:#x}"
            assert f.card_log[-1] == last, f"{mode}: card calls after loss: {f.card_log}"
            assert data in (None, b""), f"{mode}: wrote after the session was lost"
            assert len(f.fds) == (mode != "stat_lost")  # Canon owns the card: no close
            m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) | 1)   # card door closed: CfProtectOff
            f.card_lost = False
            f.fds.clear()
        else:
            assert code == 0, f"probe returned {code:#x}"
            assert len(data) == 2 * LVP_HEAD, f"record is {len(data)} B"
            h = _lvp_head(data[-LVP_HEAD:])
            assert h["magic"] == LVP_MAGIC and h["dumped"] == 0, h
            if mode == "cancelled":
                assert h["result"] == LVP_NOT_CLEANING, h
                assert h["before"][2] == 1 and h["settled"][2] == 0, "lock snapshots wrong"
            elif mode == "delayed":                 # start still queued after the 3 s wait
                assert h["result"] == 2 and h["after"][0] == 2, h
            else:                                   # refused: no stop for a refused start
                assert acts == [start], f"refused start was stopped {posts}"
                assert h["result"] == 3 and m.rd(MAIN_STATE) == 8, h
        for _, _, copy in posts:             # MainCtrl frees each act copy after handling it
            m.call(0xFFB17F38, (copy,))
        # One-shot: later ticks, even with the lock still held, write and post nothing more.
        before, count = dict(f.card), len(posts)
        f.card_log.clear()
        for _ in range(3):
            f.step()
        assert f.card == before and len(posts) == count and not f.card_log, "the probe repeated"
        if os.environ.get("SL_LV_DIAG") and mode == "live":
            assert blink_code(f, lamp) == 4, "the probe ran without lamp code 4"
        assert bool(lamp) == bool(os.environ.get("SL_LV_DIAG")), "lamp use differs from the build"
        assert m.rd(heap + 0x20) == baseline, "probe leaked heap or left the module loaded"
        assert m.rd(REC_FLAG + 8) & 1 == 1 and not f.fio_open


LAMP_ON, LAMP_OFF = 0xFFACD70C, 0xFFACD6D0          # Canon's CF-lamp routines (rom30d.h)


def lamp_stubs(f):
    """Record the resident's calls to Canon's CF-lamp routines as (on, hold)."""
    calls = []
    f.m.stubs[LAMP_ON] = lambda _: calls.append((1, f.reg(UC_ARM_REG_R0)))
    f.m.stubs[LAMP_OFF] = lambda _: calls.append((0, f.reg(UC_ARM_REG_R0)))
    return calls


def blink_code(f, calls, ticks=64):
    """Step 64 ticks (two 3.2 s cycles) and return the flashes per cycle."""
    calls.clear()
    for _ in range(ticks):
        assert f.step() == 100, "the diagnostic guest stopped stepping"
    assert len(calls) == ticks and all(hold == 0 for _, hold in calls), f"lamp calls {calls}"
    on = [v for v, _ in calls]
    runs = sum(1 for i in range(ticks) if on[i] and not on[i - 1])
    assert runs % 2 == 0, f"uneven lamp cycles {on}"
    return runs // 2


def lv_probe_diag(rom, built):
    """SL_LV_DIAG=1 diagnostic build only (run with --only): while MainCtrl's GUI lock [0x1CA4]
    holds, the CF lamp flashes the furthest gate the armed E1 probe reached, every 32 ticks:
    1 capture busy, 2 card lock refused, 3 module load failed (4, the module ran:
    lv_probe_session). A retired guest holds the lamp lit. Every lamp call goes to Canon's own
    routines with hold 0. [EMU] control flow only."""
    assert os.environ.get("SL_LV_DIAG"), "lv_probe_diag needs the SL_LV_DIAG=1 build"
    for mode, want in (("capture", 1), ("recorder", 2), ("heap", 3), ("retired", None)):
        f = Fixture(rom, built)
        m = f.m
        calls = lamp_stubs(f)
        f.install()
        m.u.mem_write(f.symbols["S"] + S_DIAG + 0x53, b"\x01")    # Live View test armed
        for _ in range(3):
            f.step()
        assert not calls and not f.card_log, f"{mode}: lamp or card used without the lock"
        if mode == "capture":
            m.wr(CAPTURE + 8, 0x10D)
        elif mode == "recorder":
            m.wr(REC_FLAG, 4)                         # SRec_Cf's flag is not the parked object
        elif mode == "heap":
            m.wr(HEAP_MOCK + 0x20, 0x1000)
        else:
            m.wr(MAIN_STATE, 0x40)                    # MainCtrl's shutdown phase
        m.wr(LV_LOCK, 1)
        if want is None:
            for _ in range(3):
                assert f.step() == 1000, "powering off did not retire the guest"
            assert calls and set(calls) == {(1, 0)}, f"retired lamp calls {calls}"
        else:
            got = blink_code(f, calls)
            assert got == want, f"{mode}: lamp code {got}, expected {want}"
            assert not f.card_log and not f.fio_open, f"{mode}: card used {f.card_log}"
        m.wr(LV_LOCK, 0)
        if want is not None:
            calls.clear()
            f.step()
            assert not calls, f"{mode}: lamp driven after the lock dropped"


def failed_start(rom, built):
    for result in (0, 3, 5):
        _, entry = boot(rom, built, result)
        assert entry is None, "scheduled a failed task creation"


def require_rejection(case, name, rom, built):
    try:
        case(rom, built)
    except AssertionError as failure:
        if not str(failure):
            raise  # A broken fixture is not a successful control.
        print(f"REJECTED {name}: {failure}")
    else:
        raise AssertionError(f"accepted control for {name}")


def require_build_rejection(name, directory, mutation, pair_dir=None):
    try:
        build(directory, mutation, pair_dir=pair_dir)
    except subprocess.CalledProcessError:
        print(f"REJECTED {name}: build.sh rejected control")
    else:
        raise AssertionError(f"build.sh accepted control for {name}")


