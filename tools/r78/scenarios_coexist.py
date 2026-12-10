"""R-78 Unicorn verification scenarios."""
from r78.fixture import *

def clock_tick_coexistence(rom, built):
    """Q7c: Canon's Menu/Info 1 s RTC minute-rollover timer (0xFF82EF54 -> 0xFF82AFEC ->
    GuiMainTask 0xFF825C18 case 3 -> CMD_SEND 0x10000006) must coexist cleanly with
    Silver Lantern without cancelling an open menu or an active develop job, while
    non-0x10000006 commands (incl. 0x00000006 and 0x10000007), half-shutter, and
    Canon card-protect loss keep their exact cancel/loss guards."""
    # 1) Execute Canon's real 1.0.6 ROM timer/poster/dispatcher chain in Unicorn.
    f0 = Fixture(rom, built)
    m0 = f0.m
    tm_min_addr = SCRATCH + 0x100
    m0.wr(0x2A000, 0x2A004)
    m0.wr(0x1F38, 0)
    m0.wr(0x11390, 41)
    m0.wr(tm_min_addr, 41)
    posted_gui = []
    armed_timers = []
    sent_cmds = []
    m0.stubs[0xFF8339C4] = lambda _: tm_min_addr
    m0.stubs[0xFFB153D4] = lambda _: 0
    m0.stubs[0xFFB153E0] = lambda _: 0
    m0.stubs[0xFFB15EE4] = lambda mc: (
        posted_gui.append((
            mc.u.reg_read(UC_ARM_REG_R0),
            struct.unpack("<4I", bytes(mc.u.mem_read(mc.u.reg_read(UC_ARM_REG_R1), 16))),
        )),
        0,
    )[1]
    m0.stubs[0xFFB1ED50] = lambda mc: (
        armed_timers.append((mc.u.reg_read(UC_ARM_REG_R0), mc.u.reg_read(UC_ARM_REG_R1))),
        0x42,
    )[1]
    m0.stubs[0xFFB1EBFC] = lambda mc: (mc.wr(mc.u.reg_read(UC_ARM_REG_R0), 0x12345), 0)[1]
    m0.stubs[0xFF90F0F4] = lambda mc: (
        sent_cmds.append((
            mc.u.reg_read(UC_ARM_REG_R0),
            mc.u.reg_read(UC_ARM_REG_R1),
            mc.u.reg_read(UC_ARM_REG_R2),
            mc.u.reg_read(UC_ARM_REG_R3),
        )),
        0,
    )[1]
    # Unchanged minute: no GUI post, timer still re-arms for 1000 ms.
    m0.call(0xFF82EF54)
    assert posted_gui == [], f"unchanged minute posted {posted_gui}"
    assert armed_timers == [(1000, 0xFF82EF54)] and m0.rd(0x2190) == 0x42
    # Minute rolls over 41 -> 42: posts {5, 3, 0, 0} to [0x2A000], updates [0x11390], re-arms.
    m0.wr(tm_min_addr, 42)
    m0.call(0xFF82EF54)
    assert posted_gui == [(0x2A004, (5, 3, 0, 0))], f"minute rollover posted {posted_gui}"
    assert m0.rd(0x11390) == 42 and armed_timers == [(1000, 0xFF82EF54), (1000, 0xFF82EF54)]
    # GuiMainTask case 5 calls 0xFF825C18(msg[1]=3, msg[2]=0) -> CMD_SEND(0x10000006, ...).
    m0.call(0xFF825C18, (posted_gui[0][1][1], posted_gui[0][1][2]))
    assert sent_cmds == [(CMD_CLOCK_TICK, 0x12345, 0, 3)], f"0xFF825C18 sent {sent_cmds}"

    # 2) Coexistence in Canon MENU (GUI_MODE == 2) with real Canon heap and CtrlSrv.
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
    originals = dict(f.card)
    f.install()
    menu_win = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xCAFE))
    assert m.call(SHOW, (menu_win,)) == 0 and m.rd(WINDOW_HEAD) == menu_win
    f.wr(GUI_MODE, 2)
    baseline = m.rd(heap + 0x20)
    s = f.symbols["S"]

    # 2a) Panel closed in MENU: 0x10000006 passes through to Canon and does not open SL.
    m.executed.clear()
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 in m.executed, "0x10000006 blocked from Canon while SL was closed"
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win

    # 2b) Pending open race: non-0x10000006 (incl. 0x00000006) MUST cancel a pending DELETE
    #     before sl_task opens the panel, while exact CMD_CLOCK_TICK (0x10000006) survives.
    f.send(CMD_DELETE)
    f.send(0x00000006)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win, \
        "0x00000006 failed to cancel pending DELETE open request (blanket 0x06 check)"
    m.executed.clear()
    f.send(CMD_DELETE)
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 in m.executed, "0x10000006 blocked before controller linked"
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu_win and m.rd(0x5958) == s + S_CTRL, \
        "0x10000006 cancelled pending DELETE open request"

    # 2c) Panel open & idle: 0x10000006 consumed cleanly, no Canon leak, no dirty repaint.
    m.executed.clear()
    f.send(CMD_CLOCK_TICK)
    assert 0xFF8249E8 not in m.executed, "0x10000006 leaked to Canon while SL menu open"
    assert m.u.mem_read(s + 0x44 + 0x50, 1)[0] == 0, "0x10000006 spuriously dirtied menu"
    f.step()
    assert m.rd(WINDOW_HEAD) == guest and m.rd(0x5958) == s + S_CTRL

    # 2d) Mid-develop: 0x10000006 fires while sl_task is preempted at creat -> NOT cancelled!
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)

    def start_and_pause(after_pause):
        created = []

        def on_create(path):
            if not path.endswith(".JPG"):
                return
            created.append(path)
            f.paused = True
            m.u.emu_stop()

        f.on_create = on_create
        f.card_log.clear()
        f.send(CMD_SET)
        f.step(pause=True)
        assert created == ["A:/SL/S0003_00.JPG"] and m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
        after_pause()
        f.step()

    def card_without_diags():
        return {k: v for k, v in f.card.items() if not k.startswith("A:/SL/Q7DIAG")}

    def inject_clock_tick():
        req_before = m.rd(s + 0x44 + 0x38)
        m.executed.clear()
        f.send(CMD_CLOCK_TICK)
        assert 0xFF8249E8 not in m.executed, "0x10000006 leaked to Canon during develop"
        assert m.rd(s + 0x44 + 0x38) == req_before, "0x10000006 moved S.ui.request during develop"

    start_and_pause(inject_clock_tick)
    code = m.rd(s + S_DEV_CODE)
    rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
    assert code not in (0x107, 0x108), f"0x10000006 cancelled/lost develop: code={code:#x}"
    assert not (rec[0] >> 24 & Q7_WHY_REQUEST), f"0x10000006 recorded Q7_WHY_REQUEST: {rec[0]:#x}"
    assert m.rd(WINDOW_HEAD) == guest and m.rd(0x5958) == s + S_CTRL, \
        "0x10000006 closed panel during develop"
    assert card_without_diags() == originals and (m.rd(REC_FLAG + 8) & 1) == 1

    # 2e) Differential non-blanket controls: 0x00000006 (NOT 0x10000006), 0x10000005, and
    #     CMD_PLAY (0x10000000) MUST STILL cancel develop immediately with Q7_WHY_REQUEST!
    for bad_cmd in (0x00000006, 0x10000005, CMD_PLAY):
        def send_bad(cmd=bad_cmd):
            m.executed.clear()
            f.send(cmd)
            assert 0xFF8249E8 in m.executed, f"{cmd:#010x} was swallowed instead of forwarded"

        start_and_pause(send_bad)
        code = m.rd(s + S_DEV_CODE)
        rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
        assert code == 0x107 and (rec[0] >> 24 & Q7_WHY_REQUEST) and rec[7] == bad_cmd, \
            f"{bad_cmd:#010x} failed to cancel develop: code={code:#x} rec0={rec[0]:#x} k={rec[7]:#x}"
        f.step()
        assert m.rd(WINDOW_HEAD) == menu_win and m.rd(0x5958) == SCRATCH + 0x30
        assert m.rd(heap + 0x20) == baseline and card_without_diags() == originals
        # Re-open in MENU: Home with Develop still focused; SET opens it for the next check.
        f.send(CMD_DELETE)
        f.step()
        f.send(CMD_SET)
        guest = m.rd(WINDOW_HEAD)
        assert guest != menu_win

    # 2f) After surviving 0x10000006, half-shutter still cancels immediately (STOCK).
    def tick_then_half_shutter():
        inject_clock_tick()
        f.wr(SHUTTER_STATE, 4)

    start_and_pause(tick_then_half_shutter)
    code = m.rd(s + S_DEV_CODE)
    rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
    assert code == 0x107 and (rec[0] >> 24 & Q7_WHY_STOCK), \
        f"half-shutter after clock tick failed: code={code:#x} rec0={rec[0]:#x}"
    f.step()
    f.wr(SHUTTER_STATE, 0)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(heap + 0x20) == baseline
    assert card_without_diags() == originals and (m.rd(REC_FLAG + 8) & 1) == 1 and not f.fio_open
    assert m.call(DELETE, (menu_win,)) == 0


def menu_mode_and_half_shutter(rom, built):
    """Q6b: (1) half-shutter SW1 (0x286C0 bits 0..2) immediately dismisses Silver Lantern;
    (2) in Canon MENU (GUI_MODE == 2), DELETE (0x10000001) opens Silver Lantern over Canon's
    Menu window with full native DIAL + SET + INFO + MENU + DELETE + SW1, while JUMP stays
    Canon's tab-jump in MENU and DELETE stays Canon's photo-delete in PLAY (GUI_MODE == 1)."""
    f = Fixture(rom, built)
    m = f.m
    f.install()
    s_ctrl = f.symbols["S"] + S_CTRL

    # 1) Half-shutter SW1 (0x286C0 bit 2 from 0xAE, bit 0 from 0xAB, bit 1 from 0xAF) closes panel.
    for bit in (4, 1, 2):
        guest = f.open()
        f.wr(SHUTTER_STATE, bit)
        m.u.mem_write(BACK_FB, BG)
        f.redraw(guest)
        assert f.frame() == BG, f"drew while half-shutter bit {bit:#x} was active"
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(0x5958) == SCRATCH + 0x30, \
            f"half-shutter bit {bit:#x} did not close panel"
        f.wr(SHUTTER_STATE, 0)
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window, "releasing half-shutter reopened panel"

    # 2) PLAY (GUI_MODE == 1): DELETE must NOT open Silver Lantern (Canon photo delete).
    f.wr(GUI_MODE, 1)
    f.send(CMD_DELETE)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window, "DELETE opened Silver Lantern in PLAY mode"

    # 3) Canon MENU (GUI_MODE == 2): Canon has its Menu window above bg_window.
    menu_win = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xCAFE))
    assert m.call(SHOW, (menu_win,)) == 0 and m.rd(WINDOW_HEAD) == menu_win
    f.wr(GUI_MODE, 2)
    # JUMP stays Canon's Red/Blue/Yellow menu tab jump in MENU.
    f.send(JUMP)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win, "JUMP opened Silver Lantern in Canon MENU"

    # DELETE opens Silver Lantern cleanly over Canon's Menu window.
    f.send(CMD_DELETE)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu_win and m.rd(guest + 0x2C) == menu_win and m.rd(menu_win + 0x28) == guest
    assert m.rd(0x5958) == s_ctrl
    assert_panel(f.frame(), tab=0)

    # Full native DIAL + SET + INFO work over Canon MENU without leaking to Canon.
    m.executed.clear()
    f.send(CMD_SET)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "DIAL/SET leaked to Canon in MENU mode"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE"
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)

    # DELETE closes Silver Lantern and restores Canon's Menu window with LCD still ON.
    m.executed.clear()
    f.send(CMD_DELETE)
    assert 0xFF8249E8 not in m.executed, "DELETE leaked while closing"
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(menu_win + 0x28) == 0
    assert m.rd(0x5958) == SCRATCH + 0x30 and f.frame() == BG
    assert (m.rd(DISPLAY_POWER + 8) & 3) == 1, "MENU close slept Canon LCD"

    # Re-open in MENU, then half-shutter exits MENU (GUI_MODE -> 0, SHUTTER_STATE -> 4).
    f.send(CMD_DELETE)
    f.step()
    assert m.rd(WINDOW_HEAD) != menu_win
    f.wr(GUI_MODE, 0)
    f.wr(SHUTTER_STATE, 4)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu_win and m.rd(0x5958) == SCRATCH + 0x30
    f.wr(SHUTTER_STATE, 0)
    assert m.call(DELETE, (menu_win,)) == 0


def jump_and_restore(rom, built):
    bad, _ = keys.f5_jump(rom)
    assert not bad, bad
    event, = keys.class_events(rom, 0xA2, 1)
    command = keys.event_command(rom, event)
    assert command == JUMP
    f = Fixture(rom, built)
    f.install()
    f.send(command)
    assert 0xFF8249E8 in f.m.executed, "Canon IDLE handler did not receive JUMP"
    # JUMP asks Canon for its Menu with the request Canon's IDLE handler makes for MENU.
    assert f.mode_requests == [(2, 0, True)], f"JUMP GUI-mode request {f.mode_requests}"
    assert f.menu_win is not None and f.m.rd(GUI_MODE) == 2, "Canon did not enter its Menu"
    f.step()
    guest = f.m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win), "no guest window"
    assert f.m.rd(guest + 0x2C) == f.menu_win and f.m.rd(WINDOW_TAIL) == f.bg_window,         "panel is not over Canon's Menu"
    assert f.m.rd(0x5958) == f.symbols["S"] + S_CTRL, "dial/SET controller not linked"
    assert [f.m.rd(guest + k) for k in (0x10, 0x14, 0x18, 0x1C)] == \
        list(WIN_RECT), "guest window does not cover the whole 720x480 window space"
    assert_panel(f.frame())

    # Half-height clip: window-space y 3..4 of the panel is back-buffer rows 1 and 2 only.
    f.m.u.mem_write(BACK_FB, BG)
    f.redraw(guest, PANEL_X + 1, PANEL_Y + 3, 2, 2)
    changed = {i // ROW for i, (a, b) in enumerate(zip(f.frame(), BG)) if a != b}
    assert changed == {PANEL_ROW + 1, PANEL_ROW + 2}, f"half-height clip rows {sorted(changed)}"
    f.send(command)
    f.step()
    assert f.freed == [guest]
    assert f.mode_requests[1:] == [(0, 0, True)], "JUMP close did not leave Canon's Menu"
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == f.bg_window and f.m.rd(GUI_MODE) == 0
    assert f.frame() == BG, "stock compositor failed to restore the underlying LCD"
    # The same MainCtrl request as Canon's own MENU press in IDLE (0xFF824BEC -> 0xFF825930).
    f.send(CMD_MENU)
    assert f.mode_requests[-1] == (2, 0, False), f"Canon MENU request {f.mode_requests[-1]}"


def playback(rom, built):
    f = Fixture(rom, built)
    f.install()
    f.wr(GUI_MODE, 1)
    # Trim to Canon's single-image command handler. A shim supplies the controller
    # object's command argument in r0, as the stock wrappers do.
    f.m.wr(SCRATCH + 0x30, SCRATCH + 0x40)
    f.m.wr(SCRATCH + 0x40, 0xE1A00001)  # mov r0, r1
    f.m.wr(SCRATCH + 0x44, 0xE59FF000)  # ldr pc, [pc]
    f.m.wr(SCRATCH + 0x4C, 0xFF82D6A8)
    f.send(JUMP)
    f.step()
    assert f.jumps == [1] and f.m.rd(WINDOW_HEAD) == f.bg_window, "stock PLAY JUMP changed"

    # Factory return 1 preserves CtrlSrv's command hold check. Zero skips it and
    # sends JUMP to Canon even while the hold is set.
    f.wr(0x597C, 1)
    f.send(JUMP)
    assert f.jumps == [1], "observer bypassed Canon's playback command hold"
    f.m.wr(CTRL_SLOT, SCRATCH + 0x60)
    f.m.wr(SCRATCH + 0x60, 0xE3A00000)  # mov r0, #0
    f.m.wr(SCRATCH + 0x64, 0xE12FFF1E)  # bx lr
    f.send(JUMP)
    assert f.jumps == [1, 1]


def capture(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    f.m.call(0xFF816B70)                 # Canon capture start: clears bit 1, sets bit 0 -> 0x10D
    assert f.m.rd(CAPTURE + 8) == 0x10D
    f.m.u.mem_write(BACK_FB, BG)
    f.redraw(guest)
    assert f.frame() == BG, "draw while capture flag was active"
    f.step()
    assert not f.freed and f.m.rd(CAPTURE + 8) == 0x10D, "capture object changed"
    f.m.call(0xFF816B98)                 # Canon capture end: clears bit 0, sets bit 1 -> 0x10E
    assert f.m.rd(CAPTURE + 8) == 0x10E
    f.step()
    assert f.freed == [guest], "window did not retire after capture"
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "capture end reopened the menu"
    f.open()


def draw_preemption(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    f.m.u.mem_write(BACK_FB, BG)
    row_end = BACK_FB + ROW - 1          # the end of the window's first (margin) row

    def start_capture(_uc, _access, _addr, _size, _value, _data):
        # Interrupt the draw at the end of its first row. The stock flag transition
        # itself is executed in capture(); here this is a scheduler seam.
        f.wr(CAPTURE + 8, 0x10D)

    hook = f.m.u.hook_add(UC_HOOK_MEM_WRITE, start_capture, begin=row_end, end=row_end)
    f.redraw(guest)
    f.m.u.hook_del(hook)
    assert f.frame()[row_end - BACK_FB] == PAPER
    assert f.frame()[ROW:] == BG[ROW:], "later rows drew after capture"
    f.m.call(0xFF816B98)
    f.step()
    assert f.freed == [guest], "a capture observed only during draw did not dismiss the panel"
    assert f.frame() == BG


def shutdown(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    stock_shutdown(f)


def stock_shutdown(f):
    guest = f.m.rd(WINDOW_HEAD)
    # Execute MainCtrl's direct 0x5C body while stubbing its unrelated service calls.
    for addr in (0xFF81CDD0, 0xFF823128, 0xFF81F17C, 0xFF811630, 0xFF811780,
                 0xFF82103C, 0xFF81B5E4):
        f.m.stubs[addr] = lambda _: 0
    f.m.call(0xFF824340)
    assert f.m.rd(MAIN_STATE) == 0x40
    f.m.call(0xFF8243E0)
    assert f.m.rd(MAIN_STATE) == 0x4000
    f.m.u.mem_write(BACK_FB, BG)
    f.redraw(guest)
    assert f.frame() == BG, "draw during stock shutdown"
    assert f.step() == 1000 and not f.freed, "shutdown called guest cleanup"
    f.wr(MAIN_STATE, 0)
    assert f.step() == 1000, "power-off retirement was reversed"


def guards_and_ownership(rom, built):
    f = Fixture(rom, built)
    f.wr(CTRL_SLOT, 0xFF8249E8)
    assert f.step() == 100 and f.m.rd(CTRL_SLOT) == 0xFF8249E8, "foreign prefilter overwritten"
    f.wr(CTRL_SLOT, CTRL_DEFAULT)
    f.install()
    for addr, value in ((0x8E78, 1), (CAPTURE + 8, 0x10D), (CAPTURE + 8, 0x104),
                        (0x5C74, 1), (0x5C6C, 1), (0x5C2C, 0), (0x5C2C, 2), (0x597C, 1),
                        (0x286E0, 7), (GUI_MODE, 2)):
        canon = f.m.rd(addr)
        f.wr(addr, value)
        f.send(JUMP)
        f.step()
        assert f.next_alloc == WINDOW + 0x40, f"opened with guard {addr:#x} false"
        f.wr(addr, canon)
    guest = f.open()
    f.wr(CTRL_SLOT, 0xFF8249E8)
    f.reject_window_lock = True
    assert f.step() == 100 and not f.freed, "retired task lost its window handle"
    f.reject_window_lock = False
    assert f.step() == 100 and f.freed == [guest], "lost prefilter left a guest window behind"
    assert f.step() == 1000, "lost prefilter did not park the task"
    assert f.frame() == BG and f.m.rd(CTRL_SLOT) == 0xFF8249E8, "retirement changed stock ownership"


def registration_race(rom, built):
    f = Fixture(rom, built)
    foreign = 0xFF8249E8

    hits = []

    def preempt_install(*_):
        # A stock owner arrives once, after the guest saw the factory callback and before
        # its compare-and-set. (Q5c's diagnostic takes the IRQ lock again later in the
        # same pass, so the preemption must not repeat.)
        if not hits and f.symbols["_start"] <= f.reg(UC_ARM_REG_LR) < f.symbols["_image_end"]:
            hits.append(f.reg(UC_ARM_REG_LR))
            f.wr(CTRL_SLOT, foreign)

    hook = f.m.u.hook_add(UC_HOOK_CODE, preempt_install, begin=0xFFB219E8, end=0xFFB219E8)
    f.step()
    f.m.u.hook_del(hook)
    assert hits, "guest never entered the registration critical section"
    assert f.m.rd(CTRL_SLOT) == foreign, "lost registration race overwrote stock"


def background_replacement(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    # Stock may destroy and replace its own background without resetting the
    # window manager or the CtrlSrv callback table.
    assert f.m.call(DELETE, (f.bg_window,)) == 0
    f.wr(0x1EA0, 7)
    f.step()
    assert f.freed == [f.bg_window, guest], "stock background replacement orphaned guest window"
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == f.menu_win, "guest left Canon's Menu"
    f.wr(GUI_MODE, 0)                   # Canon rebuilds the shooting screen
    f.follow_canon()
    assert f.m.rd(WINDOW_HEAD) == f.m.rd(WINDOW_TAIL) == 0
    f.bg_window = f.m.call(CREATE, (0, 0, VIEW_W, VIEW_ROWS << 1), (BACKGROUND_DRAW, 0))
    f.wr(0x1EA0, f.bg_window)
    assert f.m.call(SHOW, (f.bg_window,)) == 0
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "stock background replacement reopened the panel"
    f.open()

    # A distinct manager epoch invalidates the pointer, even if memory still
    # contains a record with the same callback.
    f.wr(0x5C50, 0x1235)
    assert f.step() == 1000 and len(f.freed) == 2, "stale window deleted after manager reset"
    assert f.m.rd(CTRL_SLOT) == CTRL_DEFAULT, "manager reset left the guest observer installed"


def stock_modal(rom, built):
    f = Fixture(rom, built)
    f.install()
    guest = f.open()
    modal = f.m.call(CREATE, WIN_RECT, (BACKGROUND_DRAW, 0))
    assert f.m.call(SHOW, (modal,)) == 0 and f.m.rd(WINDOW_HEAD) == modal
    frame = f.frame()
    assert frame == BG, "stock modal failed to paint over the guest"
    f.step()
    assert f.m.rd(WINDOW_HEAD) == modal and f.freed == [guest], "guest disturbed stock modal ownership"
    f.send(JUMP)
    f.step()
    assert f.next_alloc == modal + 0x40, "JUMP while modal allocated a guest window"
    assert f.frame() == frame, "guest changed modal pixels"
    assert f.m.call(DELETE, (modal,)) == 0
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.menu_win and f.frame() == BG, "guest reopened over Canon"
    assert not any(g and mode == 0 for mode, _, g in f.mode_requests),         "a Canon modal made the guest leave Canon's Menu"
    f.wr(GUI_MODE, 0)                   # the user leaves Canon's Menu with MENU
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.bg_window
    f.open()


def interleaving(rom, built):
    f = Fixture(rom, built)
    f.install()
    f.send(JUMP)
    f.send(JUMP)                        # reaches Canon's Menu before the panel opened
    f.step()
    assert f.m.rd(WINDOW_HEAD) == f.menu_win, "two pending JUMPs opened the menu"
    f.wr(GUI_MODE, 0)                   # the user leaves Canon's Menu
    f.step()
    f.send(JUMP)
    f.on_alloc = lambda: f.wr(GUI_MODE, 1)   # Canon starts playback during the allocation
    f.step()
    assert f.frame() == BG, "late Canon takeover still drew"
    assert f.m.rd(WINDOW_HEAD) == f.bg_window, "late Canon takeover published a window"
    f.reject_window_lock = True
    f.step()
    assert f.live == {f.bg_window}, "cancelled allocation leaked"
    f.reject_window_lock = False
    f.step()
    assert f.freed == [WINDOW + 0x40], "busy window lock did not retry delete"
    f.wr(GUI_MODE, 0)
    f.on_alloc = lambda: None
    guest = f.open()
    f.send(CMD_PLAY)                    # non-menu command dismisses the panel and is forwarded
    f.step()
    assert f.freed == [WINDOW + 0x40, guest]


def native_session(rom, built):
    f = Fixture(rom, built)
    m = f.m
    m.wr(CTRL_SLOT, 0)
    assert f.step() == 100 and m.rd(CTRL_SLOT) == 0 and f.frame() == BG
    m.wr(CTRL_SLOT, CTRL_DEFAULT)
    f.install()

    # One real 1.5 MiB Canon partition (0xFFB17E84). Two refusals are exercised against it:
    # the Q7_CANON_RESERVE floor, and fragmentation that 0xFFB17F1C reports via 0xFFB18640.
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    baseline = m.rd(heap + 0x20)
    # 1) Leave less than Q7_CANON_RESERVE (512 KiB) free: the guest must refuse before
    #    allocating anything, and must not reach Canon's fatal allocator path.
    pressure = m.call(0xFFB17F1C, (baseline - 0x40000,))
    assert pressure and m.rd(heap + 0x20) < 0x80000
    m.executed.clear()
    f.press_jump()
    f.step()
    assert 0xFFB18640 not in m.executed, "reserve floor did not refuse before allocating"
    assert 0xFFB1E6B0 not in m.executed and 0xFFB1E270 not in m.executed, "fatal allocator"
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "OOM published a window"
    assert m.rd(heap + 0x20) < 0x80000 and not f.fio_open
    m.call(0xFFB17F38, (pressure,))
    f.step()
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window

    # 2) Fragment it: about 768 KiB free in 16 KiB holes passes the reserve sum check
    #    (512 KiB + ENGINE.BIN storage), but no single hole fits ENGINE.BIN, so Canon's
    #    0xFFB17F1C returns NULL through 0xFFB18640 and the guest refuses cleanly.
    blocks = []
    while blk := m.call(0xFFB17F1C, (16384,)):
        blocks.append(blk)
    for blk in blocks[0::2]:
        m.call(0xFFB17F38, (blk,))
    assert m.rd(heap + 0x20) > 0x80000 + 0x10000 + len(f.engine)
    fragmented = m.rd(heap + 0x20)
    m.executed.clear()
    f.press_jump()
    f.step()
    assert 0xFFB18640 in m.executed, "guest missed real allocation exhaustion"
    assert 0xFFB1E6B0 not in m.executed and 0xFFB1E270 not in m.executed, "fatal allocator"
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "fragmented OOM published a window"
    assert m.rd(heap + 0x20) == fragmented and not f.fio_open, "fragmented refusal leaked"
    for blk in blocks[1::2]:
        m.call(0xFFB17F38, (blk,))
    f.step()
    assert m.rd(heap + 0x20) == baseline

    # Busy window lock on open must fail cleanly and free ENGINE.BIN with zero leak.
    f.reject_window_lock = True
    f.press_jump()
    f.step()
    f.reject_window_lock = False
    assert f.frame() == BG, "busy lock on open still drew"
    assert m.rd(heap + 0x20) == baseline and m.rd(WINDOW_HEAD) == f.bg_window, \
        "busy lock on open allocated or published a window"

    # Mid-repaint capture during atomic open_panel must stop after row 0, mark
    # dismissed, and reclaim both window and ENGINE.BIN with zero leak on the next idle step.
    row_end = BACK_FB + ROW - 1

    def trigger_capture_once(*_):
        f.wr(CAPTURE + 8, 0x10D)

    cap_hook = m.u.hook_add(UC_HOOK_MEM_WRITE, trigger_capture_once, begin=row_end, end=row_end)
    f.press_jump()
    f.step()
    m.u.hook_del(cap_hook)
    assert f.frame()[ROW:] == BG[ROW:], "open_panel kept drawing after mid-repaint capture"
    assert m.rd(heap + 0x20) < baseline - 60 and m.rd(WINDOW_HEAD) != f.bg_window
    m.call(0xFF816B98)
    f.step()
    assert m.rd(heap + 0x20) == baseline, "mid-repaint dismissal leaked window or ENGINE.BIN"
    assert m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window and f.frame() == BG

    prior = None
    for cycle in range(8):
        f.press_jump()
        f.step()
        guest = m.rd(WINDOW_HEAD)
        assert heap <= guest < heap + 0x180000 and m.rd(heap + 0x20) < baseline - len(f.engine)
        assert f.frame() != BG and m.rd(guest + 0x2c) == f.menu_win
        token = m.rd(guest + 0x24)
        if prior:
            old_handle, old_token = prior
            assert guest == old_handle and token != old_token
            # Reissue an old callback with even the current compositor identity.
            m.u.mem_write(BACK_FB, BG)
            m.wr(gui.GUI_WIN, guest)
            m.wr(gui.GUI_TASK, 0x99)
            m.call(f.symbols["draw_panel"], (guest, old_token, 0, 0), (PANEL_W, 1))
            assert f.frame() == BG, "stale callback painted a recycled window"
            m.wr(gui.GUI_WIN, 7)
            m.wr(gui.GUI_TASK, 7)
            f.redraw(guest)
            assert f.frame() != BG
        prior = guest, token
        if cycle % 2:
            m.call(0xFF816B70)
            assert m.rd(CAPTURE + 8) == 0x10D
            f.step()
            assert m.rd(WINDOW_HEAD) == guest
            m.call(0xFF816B98)
            assert m.rd(CAPTURE + 8) == 0x10E
        else:
            f.press_jump()
        f.step()
        assert m.rd(heap + 0x20) == baseline, "native window or ENGINE.BIN allocation leaked"
        assert m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window and f.frame() == BG
    f.press_jump()
    f.step()
    assert f.frame() != BG
    stock_shutdown(f)
    assert 0xFFB1E270 not in m.executed


def delete_recycled_window_race(rom, built):
    """Preempt destroy_panel right before LOCK_WINDOWS: Canon deletes the guest
    window and allocates a new stock window at the exact same recycled heap
    address. Atomic ownership verification under GUI_WINDOW_LOCK must leave
    Canon's recycled window intact and retire cleanly."""
    f = Fixture(rom, built)
    m = f.m
    f.install()
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x100000)) == 0
    guest = f.open()
    open_free = m.rd(heap + 0x20)
    assert heap <= guest < heap + 0x100000

    # Dismiss so the next sl_task step enters destroy_panel -> LOCK_WINDOWS.
    # Pause sl_task right at LOCK_WINDOWS entry (real preemptive context switch),
    # let Canon delete guest and allocate a new stock window at the same recycled
    # heap address, then resume sl_task into destroy_panel -> LOCK_WINDOWS.
    f.send(JUMP)
    raced = {"hit": False}

    def pause_at_lock(uc, *_):
        raced["hit"] = True
        uc.emu_stop()

    hook = m.u.hook_add(UC_HOOK_CODE, pause_at_lock, begin=LOCK_WINDOWS, end=LOCK_WINDOWS)
    m.u.context_restore(f.guest_context)
    m.u.emu_start(f.reg(UC_ARM_REG_PC), 0, count=600_000)
    m.u.hook_del(hook)
    assert raced["hit"] and f.reg(UC_ARM_REG_PC) == LOCK_WINDOWS, \
        "sl_task did not reach LOCK_WINDOWS in destroy_panel"
    f.guest_context = m.u.context_save()

    assert m.call(DELETE, (guest,)) == 0
    # Real Canon LIFO free-list recycles the exact same 48-byte address.
    stock_win = m.call(CREATE, (0, 0, 100, 40), (BACKGROUND_DRAW, 0xCAFE))
    assert stock_win == guest, f"expected recycled handle {guest:#x}, got {stock_win:#x}"
    assert m.call(SHOW, (stock_win,)) == 0

    rc = f.step()
    assert rc == 1000, "guest failed to retire after Canon recycled window address"
    assert m.rd(WINDOW_HEAD) == guest, "destroy_panel unlinked Canon's recycled window"
    assert m.rd(guest) == 0x1234, "destroy_panel zeroed Canon's recycled window tag"
    assert m.rd(guest + 0x20) == BACKGROUND_DRAW and m.rd(guest + 0x24) == 0xCAFE, \
        "destroy_panel corrupted Canon's recycled window"
    assert m.rd(heap + 0x20) == open_free, "destroy_panel freed Canon's recycled window"
    assert m.rd(CTRL_SLOT) == CTRL_DEFAULT, "retired task did not restore factory observer"


def framebuffer_and_rom_guards(rom, built):
    """Reject out-of-SDRAM / kernel / reserve / MMIO / flash framebuffer pointers,
    accept the uncached SDRAM alias, reject invalid lock sentinels, and retire
    without touching CtrlSrv if any R-78 ROM entry word mismatches."""
    f = Fixture(rom, built)
    m = f.m
    # Invalid GUI_WINDOW_LOCK sentinel (7) must prevent observer installation.
    m.wr(0x5C54, 7)
    assert f.step() == 100 and m.rd(CTRL_SLOT) == CTRL_DEFAULT, "installed with sentinel lock"
    m.wr(0x5C54, 0x110204)
    f.install()
    guest = f.open()
    s_base = f.symbols["S"]
    for bad_fb in (0, 7, 0x00001900, 0x0017E000, 0x00179000, 0x1017E000, 0x11000042,
                   0x07FF0000, 0x17FF0000, 0x08000040, 0x18000040,
                   0x40000000, 0xC0220000, 0xF8000000, 0xFF810000):
        m.wr(BACK_CTX + 0x10, bad_fb)
        m.wr(s_base + S_BLOCKED_DRAW, 0)
        f.redraw(guest)
        assert m.rd(s_base + S_BLOCKED_DRAW) == m.rd(s_base + S_WINDOW_REQUEST), \
            f"accepted invalid framebuffer {bad_fb:#010x}"
    # A valid cached SDRAM buffer draws as well as Canon's uncached alias.
    cached_fb = 0x01800040
    if not any(b <= cached_fb and cached_fb + FB_BYTES - 1 <= e for b, e, _ in m.u.mem_regions()):
        m.u.mem_map(cached_fb & ~0xFFF, 0x20000)
    m.u.mem_write(cached_fb, BG)
    m.wr(BACK_CTX + 0x10, cached_fb)
    m.wr(s_base + S_BLOCKED_DRAW, 0)
    f.redraw(guest)
    assert bytes(m.u.mem_read(cached_fb, FB_BYTES)) != BG, "rejected valid cached SDRAM fb"
    m.wr(BACK_CTX + 0x10, BACK_FB)

    # Mutated R-78 ROM entry word (NOOP_DRAW, unused during install) must make
    # sl_task retire before installing observer.
    bad_rom = keys.patch(rom, 0xFF92F1BC, 0xE1A00000)
    f2 = Fixture(bad_rom, built)
    assert f2.step() == 1000, "did not retire on R-78 ROM entry mismatch"
    assert f2.m.rd(CTRL_SLOT) == CTRL_DEFAULT, "installed observer despite ROM mismatch"
    # The display fact: GUI init's half-height call is part of the fingerprint.
    f3 = Fixture(keys.patch(rom, 0xFF8250B4, 0xE1A00000), built)
    assert f3.step() == 1000 and f3.m.rd(CTRL_SLOT) == CTRL_DEFAULT, \
        "installed without the traced half-height GUI init"


def stack_headroom_audit(rom, built):
    """Check static .su frame bounds and verify observed dynamic watermarks."""
    if not all(STACK_PEAKS.values()):
        # --only: measure the watermarks here instead of depending on scenario order.
        f = Fixture(rom, built)
        f.install()                 # steps sl_task
        f.redraw(f.open())          # sends a command (observer) and draws a frame
    _, _, _, su, _ = built
    assert su["draw_panel"][0] <= 32, f"draw_panel frame {su['draw_panel'][0]} B > 32 B"
    assert su["draw_panel_body"][0] <= 104, f"draw_panel_body frame {su['draw_panel_body'][0]} B > 104 B"
    assert su["observe_command"][0] <= 32, f"observe_command frame {su['observe_command'][0]} B > 32 B"
    assert su["menu_controller"][0] <= 32, f"menu_controller frame {su['menu_controller'][0]} B > 32 B"
    assert su["q7_check"][0] <= 32, f"q7_check frame {su['q7_check'][0]} B > 32 B"
    assert su["q7_verify_relocate"][0] <= 96, f"q7_verify_relocate frame {su['q7_verify_relocate'][0]} B > 96 B"
    assert su["q7_load_module"][0] <= 80, f"q7_load_module frame {su['q7_load_module'][0]} B > 80 B"
    assert su["card_lock"][0] <= 80, f"card_lock frame {su['card_lock'][0]} B > 80 B"
    assert su["sl_task"][0] <= 80, f"sl_task frame {su['sl_task'][0]} B > 80 B"
    assert su["sl_r78_30d_step"][0] <= 80, f"sl_r78_30d_step frame {su['sl_r78_30d_step'][0]} B > 80 B"
    assert su["sl_boot_c"][0] <= 16, f"sl_boot_c frame {su['sl_boot_c'][0]} B > 16 B"
    assert su["sl_root"][0] <= 64, f"sl_root frame {su['sl_root'][0]} B > 64 B"
    assert all(kind == "static" and sz <= 128 for sz, kind in su.values()), f"bad .su: {su}"
    assert 0 < STACK_PEAKS["sl_task"] <= SL_TASK_MAX_STACK, f"sl_task peak {STACK_PEAKS['sl_task']}"
    assert 0 < STACK_PEAKS["ctrl_observer"] <= CTRL_OBSERVER_MAX_STACK, \
        f"ctrl_observer peak {STACK_PEAKS['ctrl_observer']}"
    assert 0 < STACK_PEAKS["gui_draw"] <= GUI_DRAW_MAX_STACK, \
        f"gui_draw peak {STACK_PEAKS['gui_draw']}"


def jump_menu_entry(rom, built):
    """JUMP from the dark shooting IDLE screen gives the full interactive menu (R-78, R-59).
    The guest makes Canon's own MENU request (0xFF825930(2, 0) -> MainCtrl event 6, the
    MPU GUI-mode handshake that hands the dials and SET to the GUI), opens over Canon's Menu,
    takes DIAL/SET/INFO, and on its own close keys asks Canon back to IDLE. Canon-driven
    endings (half-shutter, PLAY) leave the mode to Canon. The guest never drives the LCD."""
    f = Fixture(rom, built, lcd_on=False)
    m = f.m
    s_ctrl = f.symbols["S"] + S_CTRL
    lcd_calls = []

    def note_lcd(uc, addr, *_):
        if f.symbols["_start"] <= f.reg(UC_ARM_REG_LR) < f.symbols["_image_end"]:
            lcd_calls.append(addr)

    for addr in (0xFF8497BC, 0xFF8497E4):
        m.u.hook_add(UC_HOOK_CODE, note_lcd, begin=addr, end=addr)
    assert m.rd(0x8D68) == 0 and m.rd(0x8E78) == 0 and m.rd(CAPTURE + 8) == 0x10C
    f.install()

    def guest_requests():
        return [mode for mode, _, g in f.mode_requests if g]

    # A) Physical JUMP in dark IDLE: Canon's Menu comes up (LCD on), the panel opens over it.
    f.press_jump()
    assert guest_requests() == [2] and m.rd(GUI_MODE) == 2 and m.rd(0x8D68) == 1, "JUMP did not bring up Canon's Menu"
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win) and m.rd(guest + 0x2C) == f.menu_win, "panel not opened over Canon's Menu"
    assert m.rd(0x5958) == s_ctrl, "dial/SET controller not linked over Canon's Menu"
    assert_panel(f.frame(), tab=0)
    m.executed.clear()
    f.send(CMD_SET)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "DIAL/SET leaked to Canon"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE", "DIAL/SET did not change the setting"
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    m.executed.clear()
    f.press_jump()
    assert 0xFF8249E8 not in m.executed, "closing JUMP leaked to Canon's Menu"
    f.step()
    assert f.freed == [guest] and guest_requests() == [2, 0], "JUMP close did not leave Menu"
    assert m.rd(GUI_MODE) == 0 and m.rd(WINDOW_HEAD) == m.rd(WINDOW_TAIL) == f.bg_window, "JUMP close did not return to shooting"
    assert m.rd(0x5958) == SCRATCH + 0x30 and f.frame() == BG and m.rd(0x8D68) == 0, "JUMP close left the controller or LCD"

    # B) MENU also closes a JUMP session back to shooting.
    guest = f.open()
    f.send(CMD_MENU)
    f.step()
    assert f.freed[-1] == guest and guest_requests()[-2:] == [2, 0] and m.rd(GUI_MODE) == 0, "MENU close did not return to shooting"

    # C) Half-shutter: the guest closes at once and leaves the mode to Canon.
    guest = f.open()
    before = len(f.mode_requests)
    f.wr(SHUTTER_STATE, 4)
    f.step()
    assert f.freed[-1] == guest and m.rd(WINDOW_HEAD) == f.bg_window and m.rd(GUI_MODE) == 0, "half-shutter did not close the panel"
    assert len(f.mode_requests) == before, "guest asked Canon for a mode on half-shutter"
    f.wr(SHUTTER_STATE, 0)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window, "releasing half-shutter reopened the panel"

    # D) PLAY ends the session through Canon while Canon is still in its Menu: no IDLE request.
    guest = f.open()
    before = len(guest_requests())
    f.send(CMD_PLAY)
    f.step()
    assert f.freed[-1] == guest and len(guest_requests()) == before, \
        "guest asked for IDLE while Canon's PLAY was switching modes"
    f.wr(GUI_MODE, 1)
    f.step()
    f.wr(GUI_MODE, 0)
    f.step()

    # E) MENU -> Trash (Q6b path) closes back to Canon's Menu without any guest request.
    menu = m.call(CREATE, (0, 0, VIEW_W, 480), (BACKGROUND_DRAW, 0xBEEF))
    assert m.call(SHOW, (menu,)) == 0
    m.call(0xFF8497BC)
    f.service_display_task()
    f.wr(GUI_MODE, 2)
    before = len(f.mode_requests)
    f.send(CMD_DELETE)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest != menu and m.rd(guest + 0x2C) == menu and m.rd(0x5958) == s_ctrl, "Trash session not opened over Canon's Menu"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == menu and len(f.mode_requests) == before, \
        "a Trash session left Canon's Menu"
    f.wr(GUI_MODE, 0)
    assert m.call(DELETE, (menu,)) == 0

    # F) Canon's own internal command while it enters the Menu does not cancel the session.
    f.send(JUMP)
    f.send(CMD_CANON_INTERNAL)
    f.step()
    guest = m.rd(WINDOW_HEAD)
    assert guest not in (f.bg_window, f.menu_win), "Canon's command cancelled the JUMP session"
    f.send(JUMP)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(GUI_MODE) == 0, "JUMP did not close the session"

    # G) MainCtrl refuses the mode change (one in progress): the guest waits JUMP_POLLS steps
    #    without allocating or drawing, even with the LCD on, then gives up cleanly.
    m.call(0xFF8497BC)
    f.service_display_task()
    alloc_before, before = f.next_alloc, len(f.mode_requests)
    f.canon_follows = False
    f.send(JUMP)
    assert guest_requests()[-1] == 2 and len(f.mode_requests) == before + 1, "refused request not made once"
    for _ in range(21):
        f.step()
        assert f.next_alloc == alloc_before and m.rd(WINDOW_HEAD) == f.bg_window, \
            "opened without Canon's Menu"
    assert f.frame() == BG and len(f.mode_requests) == before + 1, "refused request drew or asked again"
    f.canon_follows = True
    m.call(0xFF8497E4)
    f.service_display_task()
    f.open()
    assert not lcd_calls, f"guest drove the LCD itself: {[hex(a) for a in lcd_calls]}"


