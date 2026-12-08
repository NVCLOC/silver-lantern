"""R-78 Unicorn verification scenarios."""
from r78.fixture import *

def _synth_30d_cr2():
    """Minimal valid EOS 30D CR2 with Exif/MakerNote SensorInfo crop, a 384x256 uncompressed
    IFD2 strip (4 vivid quadrants), and a valid 2-component 12-bit LJPEG IFD3 header so
    sl_cr2src_probe and q8_preview_load execute end to end in Unicorn without private data."""
    def entry(tag, typ, cnt, val):
        return struct.pack("<HHII", tag, typ, cnt, val)
    make = b"Canon\x00"
    model = b"Canon EOS 30D\x00"
    ifd0_off, make_off, model_off = 0x10, 0x60, 0x68
    exif_off, mn_off, si_off = 0x80, 0xA0, 0xC0
    ifd1_off, ifd2_off, ifd3_off = 0xF0, 0x110, 0x170
    slices_off, raw_off, strip_off = 0x1C0, 0x1E0, 0x300
    strip_len = 384 * 256 * 3
    # Minimal 2-table DHT (DC 0 and DC 1, 1 symbol each) + SOF3 (12-bit, 2360x1798, 2 comps) + SOS
    dht_tbl0 = bytes([0x00]) + bytes([1] + [0] * 15) + bytes([0])
    dht_tbl1 = bytes([0x01]) + bytes([1] + [0] * 15) + bytes([0])
    dht_body = dht_tbl0 + dht_tbl1
    dht = b"\xFF\xC4" + struct.pack(">H", len(dht_body) + 2) + dht_body
    sof3_body = struct.pack(">BHHB", 12, 2360, 1798, 2) + bytes([1, 0x11, 0, 2, 0x11, 0])
    sof3 = b"\xFF\xC3" + struct.pack(">H", len(sof3_body) + 2) + sof3_body
    sos_body = bytes([2, 1, 0, 2, 0x10, 1, 0, 0])
    sos = b"\xFF\xDA" + struct.pack(">H", len(sos_body) + 2) + sos_body
    ljpeg = b"\xFF\xD8" + dht + sof3 + sos + b"\x00\x00\xFF\xD9"

    buf = bytearray(strip_off + strip_len)
    buf[0:16] = b"II*\x00" + struct.pack("<I", ifd0_off) + b"CR\x02\x00" + struct.pack("<I", ifd3_off)
    buf[make_off:make_off + len(make)] = make
    buf[model_off:model_off + len(model)] = model
    ifd0 = (struct.pack("<H", 4) +
            entry(0x010F, 2, len(make), make_off) +
            entry(0x0110, 2, len(model), model_off) +
            entry(0x0112, 3, 1, 1) +
            entry(0x8769, 4, 1, exif_off) +
            struct.pack("<I", ifd1_off))
    buf[ifd0_off:ifd0_off + len(ifd0)] = ifd0
    exif = struct.pack("<H", 1) + entry(0x927C, 7, 32, mn_off) + struct.pack("<I", 0)
    buf[exif_off:exif_off + len(exif)] = exif
    mn = struct.pack("<H", 1) + entry(0x00E0, 3, 13, si_off) + struct.pack("<I", 0)
    buf[mn_off:mn_off + len(mn)] = mn
    # SensorInfo (13 uint16s): words 5..8 are crop_l=84, crop_t=23, crop_r=3587, crop_b=2358 (30D active area)
    si = struct.pack("<13H", 26, 3596, 2360, 0, 0, 84, 23, 3587, 2358, 0, 0, 0, 0)
    buf[si_off:si_off + len(si)] = si
    ifd1 = struct.pack("<H", 1) + entry(0x0201, 4, 1, 0) + struct.pack("<I", ifd2_off)
    buf[ifd1_off:ifd1_off + len(ifd1)] = ifd1
    ifd2 = (struct.pack("<H", 6) +
            entry(256, 3, 1, 384) +
            entry(257, 3, 1, 256) +
            entry(259, 3, 1, 6) +
            entry(273, 4, 1, strip_off) +
            entry(277, 3, 1, 3) +
            entry(279, 4, 1, strip_len) +
            struct.pack("<I", ifd3_off))
    buf[ifd2_off:ifd2_off + len(ifd2)] = ifd2
    buf[slices_off:slices_off + 6] = struct.pack("<3H", 1, 1798, 1798)
    buf[raw_off:raw_off + len(ljpeg)] = ljpeg
    ifd3 = (struct.pack("<H", 4) +
            entry(259, 3, 1, 6) +
            entry(273, 4, 1, raw_off) +
            entry(279, 4, 1, len(ljpeg)) +
            entry(0xC640, 3, 3, slices_off) +
            struct.pack("<I", 0))
    buf[ifd3_off:ifd3_off + len(ifd3)] = ifd3
    # 4 distinct quadrants: red-orange, green-cyan, deep blue, warm gold.
    top_row = bytes([210, 70, 40]) * 192 + bytes([40, 195, 160]) * 192
    bot_row = bytes([45, 75, 215]) * 192 + bytes([215, 185, 65]) * 192
    for y in range(128):
        o = strip_off + y * 384 * 3
        buf[o:o + 384 * 3] = top_row
    for y in range(128, 256):
        o = strip_off + y * 384 * 3
        buf[o:o + 384 * 3] = bot_row
    return bytes(buf)


def lab_preview_session(rom, built):
    """Q8.3 Develop Lab full preview lifecycle through the real resident and Canon 1.0.6 ROM:
    regression for the physical white-preview / unpainted-SET / INFO-no-repaint bugs.
    Part 1 (live preview): middle of 3 RAW+JPEG pairs (101-2762), verifies paint_lab paints
    VRAM rows 2..171 (never leaving DEV tab under the lab palette), SetYUVPaletteToDisplayDevice
    programs [0x1B908], CMD_CLOCK_TICK (0x10000006) survives cleanly, INFO immediately repaints
    the highlighted field, dial -> BRIDGE ignores early SET then paints BRIDGE, and MENU
    cancels cleanly while restoring Canon's palette, window, heap and card.
    Part 2 (blocked repaint): simulating a failed repaint fails closed with Q8_E_DISPLAY (0x113),
    leaves Canon's palette untouched, rejects SET, and writes nothing to the card."""
    cr2 = _synth_30d_cr2()

    def setup():
        f = Fixture(rom, built)
        m = f.m
        heap = APP_PARTITION
        del m.stubs[0xFFB1E6B0], m.stubs[0xFFB17F1C], m.stubs[0xFFB17F38]
        for addr in (0xFFB2D7DC, 0xFFB493D8, 0xFFB1E270):
            m.stubs[addr] = lambda _: 0
        m.wr(0xDFA8, 5)
        assert m.call(0xFFB17E84, (heap, heap + 0x180000)) == 0
        baseline = m.rd(heap + 0x20)
        m.stubs[0xFFAA0994] = lambda _: 101
        m.stubs[0xFFAA092C] = lambda _: 2762
        pal_calls = []
        def stub_pal(_):
            data = bytes(m.u.mem_read(f.reg(UC_ARM_REG_R0), 64))
            m.u.mem_write(gui.YUV_TABLE, data)
            pal_calls.append(data)
            return 0
        m.wr(0xD198, 0x2A0000)
        m.wr(0x4198, 0x00650ACA)
        for num in (2761, 2762, 2763):
            f.card[f"A:/DCIM/101CANON/_MG_{num}.CR2"] = cr2
            f.card[f"A:/DCIM/101CANON/_MG_{num}.JPG"] = b"\xff\xd8\xff\xd9"
        originals = dict(f.card)
        palette = bytes(m.u.mem_read(gui.YUV_TABLE, 64))
        f.install()
        # Enter via Canon Menu -> DELETE (the canonical full-control path).
        m.wr(GUI_MODE, 2)
        f.send(CMD_DELETE)
        f.step()
        assert m.rd(WINDOW_HEAD) != f.bg_window
        open_tile(f, T_DEVELOP)
        f.send(CMD_DIAL_CW)
        f.send(CMD_DIAL_CW)
        f.step()
        assert decode(f.frame(), PANEL_ROW + 74, PANEL_X // 2 + 10, 13, paper=INK, ink=PAPER) \
            == "> DEVELOP LAB"
        m.stubs[0xFFA1173C] = stub_pal
        return f, m, heap, baseline, pal_calls, originals, palette

    def run_to_yield(f):
        uc = f.m.u
        uc.context_restore(f.guest_context)
        f.sleep_ms = f.sleep_ticks = None
        uc.emu_start(f.reg(UC_ARM_REG_PC), 0, count=200_000_000)
        assert f.pub_violation is None, f.pub_violation
        f.guest_context = uc.context_save()
        return f.sleep_ms

    # Part 1: full live preview, clock tick, INFO repaint, dial + early SET refusal, MENU cancel.
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    f.card_log.clear()
    f.send(CMD_SET)
    for _ in range(64):
        ms = run_to_yield(f)
        if pal_calls:
            break
        assert ms == 10, f"lab exited prematurely before first preview: sleep={ms} code={m.rd(s + S_DEV_CODE):#x}"
    assert len(pal_calls) == 1, f"expected first palette call, got {len(pal_calls)}"
    dev_prog = struct.unpack("<H", m.u.mem_read(s + 0x44 + 76, 2))[0]
    assert dev_prog == 0, f"IFD2 load leaked dev_prog={dev_prog} (white-preview regression!)"
    fr = f.frame()
    # Prove paint_lab actually painted VRAM (lab palette: bg=0x00, fg=0x11).
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 4, 3, paper=0x11, ink=0x00) == "STD", \
        "lab caption STD not highlighted in VRAM (paint_lab did not run!)"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 54, 3, paper=0x00, ink=0x11) == "OFF"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 92, 5, paper=0x00, ink=0x11) == "SYNC0"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 137, 8, paper=0x00, ink=0x11) == "101-2762"
    # Photo area rows 2..171 must contain quantized image indices (>= 2), not DEV tab title bar.
    photo_top = panel_row(fr, 10)[4:4 + THUMB_W]
    photo_bot = panel_row(fr, 140)[4:4 + THUMB_W]
    assert photo_top[:140] != photo_top[148:] and photo_top != photo_bot, \
        "preview photo quadrants did not paint into VRAM"
    assert any((b >> 4) >= 2 or (b & 15) >= 2 for b in photo_top), "photo area has no image colors"
    # No dithering: both screen pixels of every preview pixel carry the same palette index.
    photo = b"".join(panel_row(fr, 2 + y)[4:4 + THUMB_W] for y in range(THUMB_H))
    assert all(b >> 4 == b & 15 for b in photo), "Develop Lab preview is dithered"
    # Q7c clock tick (0x10000006) during lab preview must not cancel or disturb it.
    req_before = m.rd(s + 0x44 + 0x38)
    f.send(CMD_CLOCK_TICK)
    assert m.rd(s + 0x44 + 0x38) == req_before, "clock tick cancelled lab preview"
    assert run_to_yield(f) == 10 and m.u.mem_read(s + S_DEV_BUSY, 1)[0] == 1
    # INFO must immediately repaint the control strip with GLITCH highlighted.
    draws_before = m.rd(s + 0x18)
    f.send(CMD_INFO)
    assert run_to_yield(f) == 10
    assert m.rd(s + 0x18) == draws_before + 1, "INFO in Develop Lab did not trigger a repaint"
    fr2 = f.frame()
    assert decode(fr2, PANEL_ROW + 175, PANEL_X // 2 + 4, 3, paper=0x00, ink=0x11) == "STD"
    assert decode(fr2, PANEL_ROW + 175, PANEL_X // 2 + 54, 3, paper=0x11, ink=0x00) == "OFF", \
        "INFO did not highlight GLITCH field in VRAM"
    # Dial GLITCH OFF -> BRIDGE; immediate early SET before render must be ignored.
    f.send(CMD_DIAL_CW)
    f.send(CMD_SET)
    for _ in range(16):
        ms = run_to_yield(f)
        if len(pal_calls) >= 2:
            break
        assert ms == 10, f"early SET committed or cancelled before BRIDGE rendered (ms={ms})"
    assert len(pal_calls) == 2, "dial to BRIDGE did not render and program palette"
    assert "creat" not in f.card_log, f"early SET created a file: {f.card_log}"
    fr3 = f.frame()
    assert decode(fr3, PANEL_ROW + 175, PANEL_X // 2 + 54, 6, paper=0x11, ink=0x00) == "BRIDGE"
    assert panel_row(fr3, 10)[4:4 + THUMB_W] != photo_top, "BRIDGE did not change painted preview"
    # MENU cancels cleanly and restores Canon's palette, window, heap, and card.
    f.send(CMD_MENU)
    for _ in range(8):
        if run_to_yield(f) == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x107
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, "MENU cancel left lab palette active"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG, "panel left open after lab cancel"
    assert m.rd(heap + 0x20) == baseline, "lab preview leaked heap"
    assert f.card == originals and not f.fio_open and "creat" not in f.card_log

    # Part 2: blocked repaint -> fails closed with Q8_E_DISPLAY (0x113), palette untouched, SET rejected.
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    f.card_log.clear()
    # Reject window lock as soon as the first preview repaint is attempted (after busy repaint).
    f.send(CMD_SET)
    assert run_to_yield(f) == 10             # first IFD2 read yield (busy repaint already ran)
    f.reject_window_lock = True
    for _ in range(64):
        ms = run_to_yield(f)
        if ms == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x113, f"blocked paint returned {m.rd(s + S_DEV_CODE):#x}, want 0x113"
    assert not pal_calls and bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, \
        "blocked paint modified Canon's palette"
    assert "creat" not in f.card_log and f.card == originals
    f.reject_window_lock = False
    f.send(CMD_DIAL_CCW)                     # repaint the Develop page (stays on it)
    f.send(CMD_DIAL_CW)
    f.step()
    assert decode(f.frame(), PANEL_ROW + 90, PANEL_X // 2 + 10, 19) == "STATE:ERR CODE:0113", \
        "blocked paint state line missing"
    assert decode(f.frame(), PANEL_ROW + 106, PANEL_X // 2 + 10, 22) == "PREVIEW DISPLAY FAILED", \
        "blocked paint error text missing"
    f.send(CMD_MENU)
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG
    assert m.rd(heap + 0x20) == baseline

    lab_full_colour(setup, run_to_yield)


# Canon's image plane (RESEARCH 4ao): 0xFFA12F08 latches (buffer, x, y, w, h, cb, arg) at
# 0x1BAEC.., 0xFFA13074 requests layer state 2, and the commit 0xFFA12BC0 writes the layer byte
# [0x8D66] (0xF5 for a 0xFFA12F08 request, 0x0A for state 2). Modelled at those three entries.
PLANE_ADDR, PLANE_LAYER = 0x1BAEC, 0x8D66
PLANE_W, PLANE_H, PLANE_STRIDE = 704, 240, 1080
CANON_VRAM = 0x10600040                 # the buffer playback left on the plane


def plane_rgb(buf):
    """Decode a U Y0 V Y1 Y2 Y3 (signed U/V, BT.601 full range) frame to rows of RGB."""
    out = []
    for y in range(PLANE_H):
        row = []
        line = buf[y * PLANE_STRIDE:(y + 1) * PLANE_STRIDE]
        for x in range(0, PLANE_W, 4):
            u, v = [c - 256 if c > 127 else c for c in (line[x * 3 // 2], line[x * 3 // 2 + 2])]
            for luma in (line[x * 3 // 2 + 1], *line[x * 3 // 2 + 3:x * 3 // 2 + 6]):
                row.append(tuple(max(0, min(255, round(c))) for c in (
                    luma + 1.402 * v, luma - 0.344 * u - 0.714 * v, luma + 1.772 * u)))
        out.append(row)
    return out


def lab_full_colour(setup, run_to_yield):
    """COLOR FULL: the lab render goes to Canon's image plane in full colour, the overlay's
    photo window turns transparent over it, COLOR 16 hands the plane back to Canon's buffer
    and layer state and repaints the 16-colour preview of the same render, and MENU restores
    Canon's plane before the buffer returns to the heap."""
    f, m, heap, baseline, pal_calls, originals, palette = setup()
    s = f.symbols["S"]
    canon = [CANON_VRAM, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    calls, commits, state = [], [], {"req": 0}

    def stub_set(_):
        sp = f.reg(UC_ARM_REG_SP)
        args = [f.reg(r) for r in (UC_ARM_REG_R0, UC_ARM_REG_R1, UC_ARM_REG_R2, UC_ARM_REG_R3)]
        args += [m.rd(sp + 4 * i) for i in range(3)]
        own = args[0] != CANON_VRAM
        frame = bytes(m.u.mem_read(args[0] & ~0x10000000, PLANE_H * PLANE_STRIDE)) if own else None
        for i in range(5):
            m.wr(PLANE_ADDR + 4 * i, args[i])
        state["req"] = 1
        calls.append((args, frame))
        return 0

    def stub_state2(_):
        state["req"] = 2
        return 0

    def stub_commit(_):
        m.u.mem_write(PLANE_LAYER, b"\xF5" if state["req"] == 1 else b"\x0A")
        commits.append(m.rd(PLANE_ADDR))
        state["req"] = 0
        return 0

    m.stubs[0xFFA12F08], m.stubs[0xFFA13074], m.stubs[0xFFA12BC0] = stub_set, stub_state2, stub_commit

    def run_until(done, what):
        for _ in range(64):
            ms = run_to_yield(f)
            if done():
                return
            assert ms in (10, 50), f"{what}: sleep={ms} code={m.rd(s + S_DEV_CODE):#x}"
        raise AssertionError(f"{what} never happened")

    def photo(fr):
        return b"".join(panel_row(fr, 2 + y)[4:4 + THUMB_W] for y in range(THUMB_H))

    f.card_log.clear()
    f.send(CMD_SET)
    run_until(lambda: pal_calls, "first FULL preview")
    (args, full_frame), = calls
    assert args[0] & 0x10000000 and args[1:] == [0, 0, PLANE_W, PLANE_H, 0, 0], \
        f"image plane request {[hex(a) for a in args]}"
    assert commits == [args[0]] and m.u.mem_read(PLANE_LAYER, 1) == b"\xF5", "plane not committed"
    assert pal_calls[0][8] == 0x00 and pal_calls[0][0] >= 0xF0 and pal_calls[0][4] >= 0xF0, \
        "FULL palette: entry 2 must be transparent, black and white opaque"
    fr = f.frame()
    assert photo(fr) == b"\x22" * (THUMB_W * THUMB_H), "FULL left opaque pixels in the photo window"
    assert decode(fr, PANEL_ROW + 175, PANEL_X // 2 + 206, 10, paper=0x00, ink=0x11) == "COLOR:FULL"
    rgb = plane_rgb(full_frame)
    assert rgb[10][10] == (0, 0, 0) and rgb[230][350] == (0, 0, 0), "plane outside the window not black"

    # INFO x3 -> COLOR, dial -> 16: Canon's plane and layer back, the same render in 16 colours.
    for _ in range(3):
        f.send(CMD_INFO)
        run_to_yield(f)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 2, "COLOR 16")
    assert calls[-1][0][:5] == canon and m.u.mem_read(PLANE_LAYER, 1) == b"\x0A", \
        "COLOR 16 did not restore Canon's buffer, window and layer state"
    assert pal_calls[1][8] >= 0xF0, "16-colour palette left entry 2 transparent"
    fr16 = f.frame()
    assert decode(fr16, PANEL_ROW + 175, PANEL_X // 2 + 206, 8, paper=0x11, ink=0x00) == "COLOR:16"
    indices = photo(fr16)
    assert any(b != 0x22 for b in indices), "16-colour preview not painted"
    pal = pal_calls[1]

    def pal_rgb(i):
        luma, u, v = pal[4 * i + 1], pal[4 * i + 2] - 128, pal[4 * i + 3] - 128
        return [luma + 1.402 * v, luma - 0.344 * u - 0.714 * v, luma + 1.772 * u]

    # The plane holds the same render at the window: within quantisation of the 16-colour one.
    err, n = 0.0, 0
    for py in range(0, THUMB_H, 7):
        for px in range(0, THUMB_W, 9):
            ref = pal_rgb(indices[py * THUMB_W + px] >> 4)
            ox = 72 + 2 * px                       # overlay x of this preview pixel
            got = rgb[26 + py][min(PLANE_W - 1, round(ox * PLANE_W / 720))]
            err += sum(abs(a - b) for a, b in zip(got, ref)) / 3
            n += 1
    assert err / n < 12, f"image plane does not show the lab render (mean |dRGB| {err / n:.1f})"

    # Dial -> FULL again. Canon then latches a frame of its own (playback): COLOR 16 must keep
    # it, not put back the pre-lab one, and the next FULL saves and later restores the new one.
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 3, "COLOR FULL again")
    assert calls[-1][0][0] == args[0] and m.u.mem_read(PLANE_LAYER, 1) == b"\xF5"
    canon = [CANON_VRAM + 0x80000, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    shown = len(calls)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 4, "COLOR 16 after Canon's own frame")
    assert len(calls) == shown and m.rd(PLANE_ADDR) == canon[0], \
        "COLOR 16 replaced Canon's newer frame with the pre-lab one"
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 5, "COLOR FULL over Canon's own frame")
    assert calls[-1][0][0] == args[0]
    # Canon latches yet another frame while FULL stays on; a stock change takes the plane again
    # and must save that frame, so MENU restores it and not an older one.
    canon = [CANON_VRAM + 0x100000, 0, 0, PLANE_W, PLANE_H]
    for i, v in enumerate(canon):
        m.wr(PLANE_ADDR + 4 * i, v)
    m.u.mem_write(PLANE_LAYER, b"\x0A")
    f.send(CMD_INFO)                        # COLOR -> stock
    run_to_yield(f)
    f.send(CMD_DIAL_CW)
    run_until(lambda: len(pal_calls) >= 6, "stock change in FULL")
    assert calls[-1][0][0] == args[0] and m.rd(PLANE_ADDR) == args[0]
    # MENU: Canon's plane is back before the heap is.
    f.send(CMD_MENU)
    for _ in range(8):
        if run_to_yield(f) == 100:
            break
    assert m.rd(s + S_DEV_CODE) == 0x107
    assert [m.rd(PLANE_ADDR + 4 * i) for i in range(5)] == canon and \
        m.u.mem_read(PLANE_LAYER, 1) == b"\x0A", "MENU left the image plane on the lab's buffer"
    assert bytes(m.u.mem_read(gui.YUV_TABLE, 64)) == palette, "MENU left the lab palette"
    f.step()
    assert m.rd(WINDOW_HEAD) == f.bg_window and f.frame() == BG
    assert m.rd(heap + 0x20) == baseline, "full-colour preview leaked heap"
    assert f.card == originals and "creat" not in f.card_log


