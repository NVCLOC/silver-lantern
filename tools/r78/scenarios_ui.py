"""R-78 Unicorn verification scenarios."""
from r78.fixture import *

def canon_gui_geometry(rom, built):
    """Canon's GUI init yields [0x5C2C] = 1, a 721/720/240 back context over a 360-byte-row
    uncached buffer, a 720x240 front surface, and a 720x480 IDLE background. Q6 installs,
    opens on it, and leaves Canon's scan-out buffer completely untouched (R-83 removed)."""
    f = Fixture(rom, built)
    m = f.m
    assert m.rd(HALF_HEIGHT) == 1, "Q5b assumed [0x5C2C] == 0"
    assert [m.rd(BACK_CTX + k) for k in (4, 8, 0xC, 0x10)] == [721, VIEW_W, VIEW_ROWS, BACK_FB]
    assert [m.rd(FRONT_CTX + k) for k in (4, 8, 0xC, 0x10)] == [VIEW_W, VIEW_W, VIEW_ROWS, FRONT_FB]
    assert m.rd(FRONT_SURFACE) == m.rd(FRONT_CONTEXT) == FRONT_CTX and m.rd(SCANOUT) == FRONT_FB
    assert m.rd(0x5C34) == BACK_CTX and m.rd(BACK_CTX) == m.rd(FRONT_CTX) == m.rd(gui.GUI_MAGIC)
    assert [m.rd(f.bg_window + k) for k in (0x10, 0x14, 0x18, 0x1C)] == [0, 0, VIEW_W, 480]
    assert gui.u32(rom, 0xFFA11328) == 0xE354003F, "palette encoder opacity threshold moved"
    assert gui.u32(rom, 0xFFA114FC) == 0xE2422080, "palette U offset-128 subtract moved"
    assert gui.u32(rom, 0xFFA11500) == 0xE2433080, "palette V offset-128 subtract moved"
    f.install()
    assert f.front() == FRONT_BG, "Q6 wrote Canon scan-out buffer"
    f.open()
    assert_panel(f.frame())
    assert f.front() == FRONT_BG, "Q6 wrote Canon scan-out buffer while open"


def neutral_chroma_palette(rom, built):
    """INFO-mode neon-green fix (R-26): Canon 0xFFA114AC loads [0x1B908] as
    {alpha, Y, U_off128, V_off128}. Entry 1 (0xFF, 0x00, 0x00, 0x00) has Y=0 but U=-128, V=-128
    (neon green), and entry 3 (0xFF, 0xF8, 0x10, 0xF0) is saturated magenta. visible_inks()
    must pick neutral charcoal (entry 2) and neutral white (entry 14), never green."""
    f = Fixture(rom, built)
    m = f.m
    info_pal = [
        (0x00, 0x00, 0x80, 0x80),  # 0: transparent
        (0xFF, 0x00, 0x00, 0x00),  # 1: neon green (Y=0, U=-128, V=-128) — Q5c trap!
        (0xFF, 0x20, 0x82, 0x7E),  # 2: neutral dark charcoal (|u|+|v|=4)
        (0xFF, 0xF8, 0x10, 0xF0),  # 3: bright magenta (|u|+|v|=224)
        (0xFF, 0x50, 0x80, 0x80),
        (0xFF, 0x60, 0x40, 0x40),  # green mid
        (0xFF, 0x70, 0x80, 0x80),
        (0xA0, 0x70, 0x80, 0x80),
        (0xFF, 0x80, 0x80, 0x80),
        (0xFF, 0x90, 0x80, 0x80),
        (0xFF, 0xA0, 0x80, 0x80),
        (0xFF, 0xB0, 0x80, 0x80),
        (0xFF, 0xC0, 0x80, 0x80),
        (0xFF, 0xD0, 0x80, 0x80),
        (0xFF, 0xE0, 0x7E, 0x82),  # 14: neutral light grey/white (|u|+|v|=4)
        (0x20, 0xFF, 0x80, 0x80),  # 15: transparent
    ]
    for i, entry in enumerate(info_pal):
        m.u.mem_write(gui.YUV_TABLE + i * 4, bytes(entry))
    f.install()
    guest = f.open()
    assert_panel(f.frame(), paper=0x22, ink=0xEE)
    # Fallback pass: if only saturated top-level entries exist, still pick a valid visible pair.
    for i in range(16):
        m.u.mem_write(gui.YUV_TABLE + i * 4, bytes((0xFF, i * 16, 0x00, 0x00)))
    f.redraw(guest)
    assert_panel(f.frame(), paper=0x00, ink=0xFF)


def interactive_menu(rom, built):
    """Exercise the full Q7 4-tab interactive menu through Canon's real CtrlSrv dispatch
    (0xFF90F424 -> 0xFF90ECA4 -> menu_controller -> ENGINE.BIN) and real Canon app heap."""
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x100000)) == 0
    baseline = m.rd(heap + 0x20)
    f.install()

    # Open with JUMP -> loads ENGINE.BIN via CfProtectOn + SHA-256 + cache flush, links controller.
    f.press_jump()
    f.step()
    assert f.cache_ops == ["DC_CLEAN_INV_ALL", "DC_CLEAN_INV_ALL", "DC_CLEAN_ALL", "IC_INV_ALL"], \
        f"unexpected cache coherence sequence: {f.cache_ops}"
    guest = m.rd(WINDOW_HEAD)
    s_ctrl = f.symbols["S"] + S_CTRL
    assert guest != f.bg_window
    assert m.rd(0x5958) == s_ctrl and m.rd(s_ctrl + 8) == SCRATCH + 0x30, \
        "menu controller not linked ahead of Canon IDLEHandler"
    # Every open starts on Home: the six tiles and Live View, Emulsion focused.
    assert_panel(f.frame(), tab=T_EMULSION)
    home = [(PANEL_ROW + 42 + 16 * i, name) for i, name in enumerate(
        ("EMULSION", "FUSION", "EXPOSURE", "LOW LIGHT", "DEVELOP", "SYSTEM", "LIVE VIEW"))]
    assert focused_row(f.frame(), home[0][0], "EMULSION")
    for row, name in home[1:]:
        assert decode(f.frame(), row, PANEL_X // 2 + 18, len(name)) == name, f"Home lacks {name}"
    for row, name in (home[2], home[6]):
        assert decode(f.frame(), row, PANEL_X // 2 + 150, 11) == "UNAVAILABLE", f"{name} not marked"
    # The dial walks the tiles and wraps (CCW from Emulsion reaches Live View) without
    # reaching Canon IDLEHandler; SET on Live View only explains why it is unavailable.
    m.executed.clear()
    f.send(CMD_DIAL_CCW)
    assert 0xFF8249E8 not in m.executed, "DIAL CCW leaked to Canon IDLEHandler"
    f.step()
    assert_panel(f.frame(), tab=None)
    assert focused_row(f.frame(), home[6][0], "LIVE VIEW")
    opts = m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9)
    f.send(CMD_SET)
    f.send(CMD_SET)
    f.step()
    assert_panel(f.frame(), tab=None, page=True)
    assert focused_row(f.frame(), PANEL_ROW + 42, "LIVE VIEW")
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 11, paper=INK, ink=PAPER) == "UNAVAILABLE"
    # Row 2 is the Film preview option, OFF at first. SET toggles the resident byte
    # q7_ui_state.lv_film (S_DIAG + 0x52) and leaves the Emulsion options alone.
    lv_film = f.symbols["S"] + S_DIAG + 0x52
    assert m.u.mem_read(lv_film, 1) == b"\x00", "Film preview not off at first open"
    f.send(CMD_DIAL_CW)
    f.step()
    assert focused_row(f.frame(), PANEL_ROW + 58, "FILM PREVIEW"), "Film preview row not focused"
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "OFF", f"Film preview shows {value!r} at first open"
    f.send(CMD_SET)
    f.step()
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "ON ", f"SET left Film preview showing {value!r}"
    assert m.u.mem_read(lv_film, 1) == b"\x01", "SET did not turn Film preview on"
    f.send(CMD_SET)
    f.step()
    value = decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER)
    assert value == "OFF", f"second SET left Film preview showing {value!r}"
    assert m.u.mem_read(lv_film, 1) == b"\x00", "SET did not turn Film preview off"
    f.send(CMD_INFO)
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    assert m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9) == opts, "Live View SET changed a setting"

    # SET opens Emulsion. Row 0 (STOCK / STD) highlighted (inverted), Row 1 (GRAIN / OFF) normal.
    f.send(CMD_SET)
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 5, paper=INK, ink=PAPER) == "STOCK"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "STD"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 18, 5) == "GRAIN"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3) == "OFF"

    # DIAL CW moves to row 1 (GRAIN) without reaching Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_DIAL_CW)
    assert 0xFF8249E8 not in m.executed, "DIAL CW leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "OFF"

    # SET (0x812) and IDLE SET (0x10000034) both cycle GRAIN: OFF -> FINE -> MED.
    m.executed.clear()
    f.send(CMD_SET)
    assert 0xFF8249E8 not in m.executed, "SET leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FINE"
    f.send(CMD_SET_IDLE)
    assert 0xFF8249E8 not in m.executed, "IDLE SET leaked to Canon IDLEHandler"
    f.step()
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "MED"

    # Navigate to row 4 (KEEP CR2) and confirm SET cannot unlock it.
    for _ in range(3):
        f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 18, 8, paper=INK, ink=PAPER) == "KEEP CR2"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 150, 9, paper=INK, ink=PAPER) == "LOCKED ON", \
        "KEEP CR2 setting was mutated"

    # OUTPUT SIZE follows KEEP CR2. SET cycles the single-frame output size.
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FAST"
    f.send(CMD_SET)
    f.send(CMD_SET)
    # Wrap CW -> row 0, CCW -> row 5.
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"
    f.send(CMD_DIAL_CCW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 8, 1, paper=INK, ink=PAPER) == ">"

    # INFO returns to the tiles (Emulsion still focused) without reaching Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_INFO)
    assert 0xFF8249E8 not in m.executed, "INFO leaked to Canon IDLEHandler"
    f.step()
    assert_panel(f.frame(), tab=T_EMULSION)
    assert focused_row(f.frame(), home[0][0], "EMULSION")

    # Fusion: SET edits HDR -> 3F 1EV.
    open_tile(f, T_FUSION)
    f.step()
    assert_panel(f.frame(), tab=T_FUSION, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 3, paper=INK, ink=PAPER) == "HDR"
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3, paper=INK, ink=PAPER) == "OFF"
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 18, 5) == "BLEND"
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 6, paper=INK, ink=PAPER) == "3F 1EV"
    # Selecting MULTI-EXP clears HDR automatically (mutual exclusion).
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, 3) == "OFF"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 150, 2, paper=INK, ink=PAPER) == "2X"

    # Exposure only explains why its controls are unavailable: SET changes nothing.
    f.send(CMD_INFO)
    open_tile(f, T_EXPOSURE)
    opts = m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9)
    for _ in range(3):
        f.send(CMD_SET)
        f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_EXPOSURE, page=True)
    for i, name in enumerate(("EV COMP", "METERING", "ZEBRAS")):
        row = PANEL_ROW + 42 + 16 * i
        ink, paper = (PAPER, INK) if i == 0 else (INK, PAPER)
        assert decode(f.frame(), row, PANEL_X // 2 + 18, len(name), paper=paper, ink=ink) == name
        assert decode(f.frame(), row, PANEL_X // 2 + 150, 11, paper=paper, ink=ink) == "UNAVAILABLE"
    assert m.u.mem_read(f.symbols["S"] + S_DIAG + 0x54, 9) == opts, "an unavailable control changed a setting"

    # Low Light: chroma NR cycles OFF -> LOW -> HIGH -> OFF.
    f.send(CMD_INFO)
    open_tile(f, T_LOW_LIGHT)
    f.step()
    assert_panel(f.frame(), tab=T_LOW_LIGHT, page=True)
    for value in ("OFF", "LOW", "HIGH", "OFF"):
        assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 18, 2, paper=INK, ink=PAPER) == "NR"
        assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 150, len(value), paper=INK, ink=PAPER) == value
        f.send(CMD_SET)
        f.step()

    # System: live Canon app-heap free RAM [0xDFA8]+0x20 readout (R-28).
    f.send(CMD_INFO)
    open_tile(f, T_SYSTEM)
    f.step()
    assert_panel(f.frame(), tab=T_SYSTEM, page=True)
    hfree = m.rd(heap + 0x20)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 21) == \
        f"HEAP {hfree:08X} KB:{hfree >> 10:04X}", "SYS free-heap readout mismatch"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 21) == \
        f"B:{BACK_FB:08X} V:{FRONT_FB:08X}", "SYS buffer readout mismatch"
    # Q7b: the diagnostic record's last two words (no job yet: zero).
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 21) == "H:00000000 W:00000000"

    # Develop: live develop trigger + state + frames readout.
    f.send(CMD_INFO)
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11) == "  VIEW LAST"
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13) == "  DEVELOP LAB"   # Q8
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 29) == "STATE:IDLE CODE:0000 ROW:0000"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 33) == "OUT:S0000-00 FRAMES:2 KEEP CR2:ON"
    for i, label in enumerate("DTR EPQ VKN".split()):     # Q8: GCS moved to SYS line 6
        assert decode(f.frame(), PANEL_ROW + 122 + 16 * i, PANEL_X // 2 + 10, 32) == \
            " ".join(f"{c}:00000000" for c in label), f"DEV diagnostic line {i}"
    # The dial walks DEVELOP -> VIEW -> LAB and wraps inside the page; CCW returns.
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16) == "  DEVELOP LATEST"
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11, paper=INK, ink=PAPER) == "> VIEW LAST"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 1
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) == "> DEVELOP LAB"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 2
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 0
    f.send(CMD_DIAL_CCW)
    f.send(CMD_DIAL_CCW)
    f.send(CMD_INFO)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP)
    assert m.u.mem_read(f.symbols["S"] + S_DEV_ACT, 1)[0] == 0, "leaving Develop kept VIEW"
    # OUTPUT SIZE is AUTO again, but MULTI-EXP 2X always develops at FULL, so it reads FULL.
    open_tile(f, T_EMULSION)
    f.send(CMD_DIAL_CCW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 150, 4, paper=INK, ink=PAPER) == "FULL", \
        "OUTPUT SIZE hides that MULTI-EXP develops at FULL"
    f.send(CMD_INFO)
    open_tile(f, T_DEVELOP)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 42, PANEL_X // 2 + 10, 16, paper=INK, ink=PAPER) == "> DEVELOP LATEST"

    # MENU closes Silver Lantern cleanly WITHOUT leaking 0x80F to Canon IDLEHandler.
    m.executed.clear()
    f.send(CMD_MENU)
    assert 0xFF8249E8 not in m.executed, "MENU leaked to Canon IDLEHandler while menu was open"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "MENU did not close panel"
    assert m.rd(0x5958) == SCRATCH + 0x30, "menu controller left linked after MENU close"
    assert m.rd(heap + 0x20) == baseline, "interactive menu leaked heap (window or ENGINE.BIN)"

    # Re-open -> Home with the last tile focused; settings persisted across module reload;
    # PLAY dismisses AND reaches Canon IDLEHandler.
    f.press_jump()
    f.step()
    assert m.rd(0x5958) == s_ctrl
    assert_panel(f.frame(), tab=T_DEVELOP)
    assert focused_row(f.frame(), home[4][0], "DEVELOP")
    f.send(CMD_SET)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 33) == "OUT:S0000-00 FRAMES:2 KEEP CR2:ON"
    m.executed.clear()
    f.send(CMD_PLAY)
    assert 0xFF8249E8 in m.executed, "PLAY was swallowed instead of forwarded to Canon"
    f.wr(GUI_MODE, 1)                   # Canon starts playback, leaving its Menu
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and m.rd(0x5958) == SCRATCH + 0x30
    assert m.rd(heap + 0x20) == baseline, "PLAY close leaked heap"
    assert all(not g or mode != 0 for mode, _, g in f.mode_requests[-1:]),         "guest asked for IDLE although Canon's PLAY ended the session"


def develop_session(rom, built):
    """DEV tab SET runs ENGINE.BIN's develop job on sl_task inside the resident's card
    session, through Canon's own FIO and dirLib wrappers (services == NULL: the module's
    1.0.6 ROM table, fingerprinted on this ROM). Every card call asserts CfProtectOn. The
    job is interrupted at the output create: half-shutter (cancel, partial output removed),
    MENU through Canon's CtrlSrv while sl_task is preempted mid-job (cancel), and Canon's
    protect handler taking the card (lost: no further card call, Canon keeps bit 0). The
    fourth card has no CR2 at all. No pixel is developed here; that is q7_photo_check.
    Q7b: each mode's diagnostic record names the failed condition with Canon's own state
    (half-shutter: STOCK with [0x286C0] = 4; MENU: REQUEST with last command 0x80F; loss:
    LOST), and the next job writes that record to A:/SL/Q7DIAG00.TXT before its own work."""
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    for mode in ("half_shutter", "menu", "lost", "no_input"):
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        f.card["A:/DCIM/100CANON/IMG_0002.JPG"] = b"\xff\xd8 not raw"
        f.card["A:/DCIM/099CANON/IMG_9999.CR2"] = cr2
        if mode != "no_input":
            f.card["A:/DCIM/100CANON/IMG_0001.CR2"] = cr2
            f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
        originals = dict(f.card)
        f.install()
        f.press_jump()
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.step()
        assert_panel(f.frame(), tab=T_DEVELOP, page=True)
        s = f.symbols["S"]
        created = []

        def on_create(path):
            created.append(path)
            if mode == "half_shutter":
                f.wr(SHUTTER_STATE, 4)
            elif mode == "menu":
                f.paused = True
                m.u.emu_stop()
            elif mode == "lost":               # Canon 0xFF812570: CfProtectOn + [0x1BEC]++
                m.u.mem_write(0x1BEC, bytes([(m.u.mem_read(0x1BEC, 1)[0] + 1) & 0xFF]))
                m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) & ~1)
                f.card_lost = True

        f.on_create = on_create
        f.card_log.clear()
        f.send(CMD_SET)                          # "> DEVELOP LATEST"
        if mode == "menu":
            f.step(pause=True)
            assert created == ["A:/SL/S0003_00.JPG"] and len(f.fds) == 2
            assert m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
            m.executed.clear()
            f.send(CMD_DIAL_CW)                  # absorbed while busy
            f.send(CMD_MENU)                     # CtrlSrv (25) preempts sl_task (30)
            assert 0xFF8249E8 not in m.executed, "MENU leaked to Canon during a develop"
        f.step()
        code = m.rd(s + S_DEV_CODE)
        state, busy = m.u.mem_read(s + S_DEV_STATE, 2)
        assert busy == 0 and state == 3, (mode, state, busy)
        if mode == "no_input":
            assert code == 0x105 and not created, f"no-CR2 card gave {code:#x}"
        else:
            assert created == ["A:/SL/S0003_00.JPG"], created
        if mode in ("half_shutter", "menu"):
            assert code == 0x107, f"{mode}: develop returned {code:#x}, not Q7_E_CANCEL"
            tail = f.card_log[f.card_log.index("creat") + 1:]
            assert sorted(tail) == ["close", "close", "remove"], tail
            assert f.card == originals, "cancelled develop left output or changed an original"
        if mode == "lost":
            assert code == 0x108, f"lost session returned {code:#x}"
            assert f.card_log[-1] == "creat", f"card calls after loss: {f.card_log}"
            assert m.rd(REC_FLAG + 8) & 1 == 0, "unlock released Canon's own protection"
            assert len(f.fds) == 2
        rec = struct.unpack("<14I", bytes(m.u.mem_read(s + S_DIAG, 56)))
        flags = m.u.mem_read(s + S_DIAG_FLAGS, 1)[0]
        # Q8: bit 0x80 (Q8_OPTS_SET) marks the once-per-boot default preset; Q7D_UNSAVED is bit 0.
        assert flags & 0x7F == 1 and rec[0] & 0xFFFF == code, (mode, flags, hex(rec[0]))
        assert (rec[13] != 0) == (mode != "no_input"), f"{mode}: own window {rec[13]:#x} at the event"
        if mode == "half_shutter":
            assert rec[0] >> 24 & Q7_WHY_STOCK and (rec[9] >> 8) & 0xFF == 4, \
                f"half-shutter record {rec[0]:#010x} GUI {rec[9]:#010x}"
            assert not rec[0] >> 24 & Q7_WHY_REQUEST, "half-shutter recorded a command"
        if mode == "menu":
            assert rec[0] >> 24 & Q7_WHY_REQUEST and rec[7] == CMD_MENU, \
                f"MENU record {rec[0]:#010x} last {rec[7]:#x}"
            assert rec[5] == rec[6] + 1 and rec[8] >> 16 == 2, ("REQUEST/DEV_REQ/COUNTS", rec[5:9])
        if mode == "lost":
            # LOST, no cancel bits; Canon's own LCD flags ride along (here LCD_ON, bit 16).
            assert rec[0] & Q7D_LOST and not rec[0] >> 28, f"lost record {rec[0]:#010x}"
        if mode == "no_input":
            assert rec[0] == 0x105 and rec[1] == 0 and rec[2] >> 16 == 0, "no event expected"
        if mode in ("lost", "no_input"):
            # Panel stays up with the failure on the DEV tab.
            assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == \
                f"STATE:ERR CODE:{code:04X}"
            assert decode(f.frame(), PANEL_ROW + 122, PANEL_X // 2 + 10, 10) == f"D:{rec[0]:08X}"
            if mode == "lost":                   # card door closed again: Canon's CfProtectOff
                m.wr(REC_FLAG + 8, m.rd(REC_FLAG + 8) | 1)
                f.card_lost = False
                f.fds.clear()
                del f.card["A:/SL/S0003_00.JPG"]
            if mode == "no_input":               # the next job saves the record first
                f.card_log.clear()
                f.send(CMD_SET)
                f.step()
                assert m.rd(s + S_DEV_CODE) == 0x105
                log = "Q7D1 " + " ".join(f"{w:08X}" for w in rec) + "\r\n"
                assert f.card.pop("A:/SL/Q7DIAG00.TXT", None) == log.encode(), "card log != record"
                assert f.card_log.index("creat") < f.card_log.index("opendir"), f.card_log
            f.send(CMD_MENU)
            f.step()
        if mode == "half_shutter":
            f.step()
            f.wr(SHUTTER_STATE, 0)
            f.step()
        if mode == "menu":
            f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, f"{mode}: panel left open"
        assert m.rd(0x5958) == SCRATCH + 0x30, f"{mode}: controller left linked"
        assert m.rd(heap + 0x20) == baseline, f"{mode}: develop leaked heap"
        assert {k: v for k, v in f.card.items()} == originals, f"{mode}: card changed"
        assert m.rd(REC_FLAG + 8) & 1 == 1 and not f.fio_open


def view_session(rom, built):
    """Q7b VIEW: DEV dial to VIEW LAST, SET loads the newest A:/SL/Snnnn_kk.THM through
    Canon's FIO under the card session, and the resident paints it: rows 2..171, bytes
    4..291, every pixel the nearest live neutral level, never dithered (owner's choice).
    Black is the darkest top-level ink, white the lightest, and a mid sample is one flat
    level. Any navigation key returns to the menu."""
    f = Fixture(rom, built)
    m = f.m
    heap = APP_PARTITION
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
    baseline = m.rd(heap + 0x20)
    # Left half black, right half white; rows 84.. a mid grey that lands between levels.
    pixels = bytes((138 if y >= 84 else 0 if x < THUMB_W // 2 else 255)
                   for y in range(THUMB_H) for x in range(THUMB_W))
    f.card["A:/SL/S0002_07.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                               0x000207, 0) + b"\x80" * (THUMB_W * THUMB_H)
    f.card["A:/SL/S0003_01.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                               0x000301, 0) + pixels
    originals = dict(f.card)
    f.install()
    f.press_jump()
    f.step()
    open_tile(f, T_DEVELOP)
    f.send(CMD_DIAL_CW)                      # DEVELOP -> VIEW LAST
    f.step()
    f.card_log.clear()
    f.send(CMD_SET)
    f.step()
    s = f.symbols["S"]
    assert m.rd(s + S_DEV_CODE) == 0, f"VIEW returned {m.rd(s + S_DEV_CODE):#x}"
    assert "creat" not in f.card_log and "write" not in f.card_log, f.card_log
    frame = f.frame()
    edge = bytes([INK]) * PANEL_BYTES
    assert panel_row(frame, 0) == edge and panel_row(frame, PANEL_ROWS - 1) == edge
    assert decode(frame, PANEL_ROW + 175, PANEL_X // 2 + 8, 13) == "VIEW S0003-01", "VIEW caption"
    for ty in (0, 41, 83):
        row = panel_row(frame, 2 + ty)
        assert row[:4] == bytes([INK, PAPER, PAPER, PAPER]), f"left frame row {ty}"
        assert row[4:4 + THUMB_W // 2] == bytes([PAPER]) * (THUMB_W // 2), f"black row {ty}"
        assert row[4 + THUMB_W // 2:4 + THUMB_W] == bytes([INK]) * (THUMB_W // 2), f"white row {ty}"
    nibbles = []
    for ty in range(84, 168):
        row = panel_row(frame, 2 + ty)[4:4 + THUMB_W]
        nibbles += [b >> 4 for b in row] + [b & 15 for b in row]
    levels = {v: nibbles.count(v) for v in set(nibbles)}
    assert len(levels) == 1 and set(levels) <= {8, 9}, f"mid-grey is dithered, not one flat ink: {levels}"
    assert panel_row(frame, 2 + THUMB_H)[4:4 + THUMB_W] == bytes([PAPER]) * THUMB_W
    # DIAL returns to the Develop page with VIEW LAST still selected and the result shown.
    f.send(CMD_DIAL_CW)
    f.step()
    assert_panel(f.frame(), tab=T_DEVELOP, page=True)
    assert decode(f.frame(), PANEL_ROW + 58, PANEL_X // 2 + 10, 11, paper=INK, ink=PAPER) == "> VIEW LAST"
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 20) == "STATE:DONE CODE:0000"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 12) == "OUT:S0003-01"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "VIEW: panel left open"
    assert m.rd(heap + 0x20) == baseline, "VIEW leaked heap"
    assert f.card == originals and not f.fio_open, "VIEW changed the card"


def themed_view_session(rom, built, capture=None):
    """Exercise the staged menu theme, color VIEW, and Canon palette replacement."""
    f = Fixture(rom, built)
    m = f.m
    del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
    for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
        m.stubs[addr] = lambda _: 0
    m.wr(0xDFA8, 5)
    assert m.call(0xFFB17E84, (APP_PARTITION, APP_PARTITION + 0x180000)) == 0
    f.install()
    stock = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
    palette_writes = []

    def display_palette(_):
        palette = bytes(m.u.mem_read(f.reg(UC_ARM_REG_R0), 64))
        palette_writes.append(palette)
        m.u.mem_write(gui.YUV_TABLE, palette)
        return 0

    m.stubs[0xFFA1173C] = display_palette
    f.open()
    f.step()  # repaint through the palette installed after the first complete draw
    assert len(palette_writes) == 1 and palette_writes[-1] != stock, "settings palette was not installed"
    theme = palette_writes[-1]
    assert theme[24] == 0xFF, "amber theme ink missing"
    # Every themed entry is its docs/GUI_DESIGN_SPEC.md section 3 colour in full-range BT.601.
    spec = dict((name, tuple(map(int, rgb))) for name, *rgb in re.findall(
        r"^\| `(\w+)` \| \((\d+), (\d+), (\d+)\) \|",
        (ROOT / "docs/GUI_DESIGN_SPEC.md").read_text(encoding="utf-8"), re.M))
    for i, name in enumerate(("CHARCOAL", "CHARCOAL_2", "CHARCOAL_3", "CHARCOAL_4", "SILVER",
                              "SILVER_DIM", "AMBER", "AMBER_DIM", "RED_DIM", "GREEN_DIM",
                              "CYAN_DIM", "AMBER_BG")):
        r, g, b = spec[name]
        want = (round(0.299 * r + 0.587 * g + 0.114 * b),
                round(128 - 0.168736 * r - 0.331264 * g + 0.5 * b),
                round(128 + 0.5 * r - 0.418688 * g - 0.081312 * b))
        assert tuple(theme[4 * i + 1:4 * i + 4]) == want, f"theme {name} differs from GUI_DESIGN_SPEC"
    # The theme also reaches a JUMP session: f.open() pressed JUMP, which went through
    # Canon's own Menu request (GUI mode 2), and the palette was still installed.
    assert m.rd(GUI_MODE) == 2, "themed session was not a JUMP session in Canon's Menu"
    # Home (GUI_DESIGN_SPEC): large amber title, 2x3 tiles with icons, Emulsion focused,
    # Exposure marked unavailable, Live View entry in the footer.
    panel = f.frame()
    x = PANEL_X // 2
    assert decode(panel, PANEL_ROW + 4, x + 8, 14, wide=1, tall=1,
                  paper=0x11, ink=0x66) == "SILVER LANTERN"
    assert decode(panel, PANEL_ROW + 8, x + 296 - 8 - 24, 4, paper=0x11, ink=0x44) == "Home"
    tiles = ((0x22, 0x66, "Emulsion", "Look & output"), (0x11, 0x44, "Fusion", "HDR & multi-exp"),
             (0x11, 0x44, "Exposure", "Tone & metering"), (0x11, 0x44, "Low Light", "Noise & detail"),
             (0x11, 0x44, "Develop", "Render & review"), (0x11, 0x44, "System", "Status & info"))
    for i, (bg, fg, name, sub) in enumerate(tiles):
        top, left = PANEL_ROW + 27 + 48 * (i // 2), x + 6 + 146 * (i % 2)
        assert panel[(top - 0) * ROW + left] == (0x66 if i == 0 else 0x33), f"{name} tile border"
        assert decode(panel, top + 9, left + 40, len(name), paper=bg, ink=fg) == name, f"tile {name}"
        assert decode(panel, top + 20, left + 40, len(sub), paper=bg, ink=0x55) == sub, f"{name} subtitle"
        icon = b"".join(panel[(top + 10 + k) * ROW + left + 8:(top + 10 + k) * ROW + left + 32] for k in range(24))
        assert set(icon) == {bg, fg}, f"{name} icon not drawn in its tile inks"
    assert decode(panel, PANEL_ROW + 27 + 48 + 31, x + 6 + 40, 11, paper=0x11, ink=0x88) == "Unavailable"
    assert decode(panel, PANEL_ROW + 180, x + 8, 14, paper=0x11, ink=0x55) == "LV unavailable"
    assert decode(panel, PANEL_ROW + 180, x + 176, 19, paper=0x11, ink=0x44) == "Dial move  SET open"
    if capture:
        capture("Home", panel, theme)
    # SET opens Emulsion: page title, its options in the spec's mixed-case labels.
    f.send(CMD_SET)
    f.step()
    panel = f.frame()
    assert decode(panel, PANEL_ROW + 8, x + 296 - 8 - 48, 8, paper=0x11, ink=0x44) == "Emulsion"
    assert decode(panel, PANEL_ROW + 51, x + 13, 10, paper=0x22, ink=0x66) == "Film stock"
    assert decode(panel, PANEL_ROW + 59, x + 13, 26, paper=0x22, ink=0x55) == "Color and tone of the JPEG"
    if capture:
        capture("Emulsion", panel, theme)
    f.send(CMD_INFO)

    palette = bytearray(bytes((255, 0, 128, 128, 255, 255, 128, 128)) + theme[8:])
    palette[::4] = b"\xff" * 16
    palette = bytes(palette)
    n = THUMB_W * THUMB_H
    packed = bytes((0x6A,)) * n
    f.card["A:/SL/S0003_01.THM"] = struct.pack("<4I", THUMB_MAGIC, THUMB_W | THUMB_H << 16,
                                              0x000301, 0x31565559) + b"\x80" * n + palette + packed
    open_tile(f, T_DEVELOP)
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    f.step()
    f.step()  # repaint with color indices after the luma frame established ownership
    s = f.symbols["S"]
    assert m.rd(s + S_DEV_CODE) == 0
    assert palette_writes[-1] == palette, "saved color palette was not programmed"
    assert panel_row(f.frame(), 65)[4:4 + THUMB_W] == packed[:THUMB_W], "VIEW lost packed color"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) != f.bg_window and palette_writes[-1] == theme, "VIEW did not go back"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and palette_writes[-1] == stock, "theme survived exit"

    f.open()
    replacement = bytes((0xFF, 35, 125, 125)) + stock[4:]
    m.u.mem_write(gui.YUV_TABLE, replacement)
    f.send(CMD_MENU)
    f.step()
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == replacement, "overwrote Canon replacement"

    # Begin a new activation and interrupt before all settings rows have been drawn.
    palette_writes.clear()
    row_end = BACK_FB + PANEL_ROW * ROW + PANEL_X // 2 + PANEL_BYTES - 1

    def interrupt(_uc, _access, _addr, _size, _value, _data):
        if m.rd(WINDOW_HEAD) != f.bg_window:
            f.wr(CAPTURE + 8, 0x10D)

    hook = m.u.hook_add(UC_HOOK_MEM_WRITE, interrupt, begin=row_end, end=row_end)
    f.open()
    m.u.hook_del(hook)
    assert not palette_writes and bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == replacement, \
        "capture interrupted the first draw after its palette had already changed"
    assert m.rd(CAPTURE + 8) == 0x10D
    m.call(0xFF816B98)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window


def lab_session(rom, built):
    """Q8 DEVELOP LAB through the real resident: DEV dial to the third action, SET runs the
    lab job on sl_task inside the card session. Canon's playback photo is read through the
    module's pinned calls (0xFF84144C getter of [0x4198], GetDirNumFromDcfID 0xFFAA0994,
    GetFileNumFromDcfID 0xFFAA092C); the DCF manager's two message routines are stubbed with
    the folder/file Canon would answer. Refusals must leave the card, Canon's overlay
    palette [0x1B908] and the heap exactly as they were:
      - JPEG-only playback photo -> 0x10D NO RAW, naming DDD-FFFF;
      - photo whose CR2 has no preview strip -> 0x10F, palette never programmed;
      - DCF manager NULL ([0xD198] == 0): Canon's routines are never entered (they assert)
        and the lab falls back to the newest CR2 (here the same preview-less CR2)."""
    cr2 = b"II*\0\x10\0\0\0CR\x02\0" + bytes(8192)
    cases = (("noraw", 5, 0x10D, "NO RAW: JPEG ONLY PHOTO 100-0005"),
             ("nopreview", 3, 0x10F, "CR2 HAS NO PREVIEW"),
             ("no_manager", 0, 0x10F, "CR2 HAS NO PREVIEW"))
    for name, photo, code, text in cases:
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        dcf_calls = []
        m.stubs[0xFFAA0994] = lambda _: (dcf_calls.append("dir"), 100)[1]
        m.stubs[0xFFAA092C] = lambda _: (dcf_calls.append("file"), photo)[1]
        m.wr(0xD198, 0 if name == "no_manager" else 0x2A0000)
        m.wr(0x4198, 0x00640005 if photo == 5 else 0x00640003)
        f.card["A:/DCIM/100CANON/IMG_0003.CR2"] = cr2
        f.card["A:/DCIM/100CANON/IMG_0005.JPG"] = b"\xff\xd8 jpeg only"
        originals = dict(f.card)
        palette = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
        f.install()
        f.press_jump()
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)                  # DEVELOP -> VIEW -> DEVELOP LAB
        f.step()
        assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) \
            == "> DEVELOP LAB", f"{name}: LAB not selected"
        f.card_log.clear()
        f.send(CMD_SET)
        f.step()
        s = f.symbols["S"]
        got = m.rd(s + S_DEV_CODE) & 0xFFFF
        assert "creat" not in f.card_log and "write" not in f.card_log, (name, f.card_log)
        assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, f"{name}: palette changed"
        want_calls = [] if name == "no_manager" else ["dir", "file"]
        assert dcf_calls == want_calls, f"{name}: DCF calls {dcf_calls}"
        assert got == code, f"{name}: code {got:#x}"
        assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == \
            f"STATE:ERR CODE:{code:04X}", f"{name}: state line"
        assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, len(text)) == text, \
            f"{name}: error line"
        f.send(CMD_MENU)
        f.step()
        assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, f"{name}: panel left open"
        assert m.rd(heap + 0x20) == baseline, f"{name}: lab leaked heap"
        assert f.card == originals and not f.fio_open, f"{name}: lab changed the card"


