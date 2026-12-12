#!/usr/bin/env python3
"""Exercise the offline R-78 interactive menu (Q6) against EOS 30D 1.0.6 MAIN_FIRMWARE.

Usage (WSL): python3 tools/r78_check.py /path/to/item1_MAIN_FIRMWARE.bin
Builds the offline native R-78 image via payload/r78/build.sh and verifies it in Unicorn.
The GUI state is produced by Canon's own code: the half-height setter 0xFF92921C(1) that
GUI init calls at 0xFF8250B4, then GUI init 0xFF92EDD4, which builds the 720x240 front
surface (0xFF925E7C, display device 0xFFA11C90) and the 720x480 back context (0xFF925F88).
Only allocators, semaphores and display-register helpers are stubbed. GPLv2.
Part of Silver Lantern.
"""
import argparse
import hashlib
import os
import subprocess
import sys
import tempfile
from pathlib import Path

_TOOLS_DIR = str(Path(__file__).resolve().parent)
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

from r78.fixture import *  # noqa: F401,F403
from r78.scenarios_ui import (
    canon_gui_geometry, develop_session, interactive_menu, lab_session,
    neutral_chroma_palette, themed_view_session, view_session,
)
from r78.scenarios_lab import lab_preview_session
from r78.scenarios_coexist import (
    background_replacement, capture, clock_tick_coexistence,
    delete_recycled_window_race, draw_preemption, framebuffer_and_rom_guards,
    guards_and_ownership, interleaving, jump_and_restore, jump_menu_entry,
    menu_mode_and_half_shutter, native_session, playback, registration_race,
    shutdown, stack_headroom_audit, stock_modal,
)
from r78.scenarios_lv import (
    failed_start, lv_probe_diag, lv_probe_session,
    require_build_rejection, require_rejection,
)


def main():
    if not __debug__:
        raise SystemExit("run without Python optimization so assertions are active")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("main_firmware", type=Path)
    parser.add_argument("--only", action="append", default=[],
                        help="Run a named scenario or behavioral control (repeatable).")
    args = parser.parse_args()
    rom = args.main_firmware.read_bytes()
    assert args.only or not os.environ.get("SL_LV_DIAG"),         "SL_LV_DIAG builds the diagnostic resident: run only lv_probe_diag / lv_probe_session"
    assert hashlib.sha256(rom).hexdigest() == ROM_HASH, "requires the pinned Canon 30D 1.0.6 image"

    with tempfile.TemporaryDirectory(prefix="sl-r78-") as tmp:
        directory = Path(tmp)
        cases = (canon_gui_geometry, neutral_chroma_palette, interactive_menu, develop_session,
                 view_session, themed_view_session, lab_session, lab_preview_session, clock_tick_coexistence,
                 menu_mode_and_half_shutter, jump_and_restore, playback, capture, draw_preemption,
                 shutdown, guards_and_ownership, registration_race, background_replacement,
                 stock_modal, interleaving, native_session, delete_recycled_window_race,
                 framebuffer_and_rom_guards, jump_menu_entry, lv_probe_session, failed_start,
                 stack_headroom_audit)
        controls = [
            ("recycled_handle_token", native_session, ("user != pending", "((void)user, 0)")),
            ("fatal_allocator", native_session,
             ("ROM(SL_MM_FN_ALLOC,", "ROM(SL_MM_FN_ALLOC_MEMORY,")),
            ("window_free_leak", native_session,
             ("if (record) { free_win(record); return 1; }",
              "if (record) { return 1; }")),
            ("draw_blocked_not_recorded", draw_preemption,
             ("if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }",
              "if (!may_draw(pending, owned)) { break; }")),
            ("delete_recycled_race", delete_recycled_window_race,
             ("    } else if (!powering_off() && capture_idle()) {\n        record = find_owned_window_locked();",
              "    } else if (!powering_off() && capture_idle()) {\n        record = (native_window *)S.window;")),
            ("fb_guard_bypass", framebuffer_and_rom_guards,
             ("if ((fb & 0xE0000003u) || phys < SL_MM_SYS_POOL_START",
              "if (fb == 0 || phys < 0x1000u")),
            ("rom_fingerprint_bypass", framebuffer_and_rom_guards,
             ("if (!rom_verified()) return retire_guest(0);",
              "if (0 && !rom_verified()) return retire_guest(0);")),
            ("publication_order", jump_and_restore,
             ("S.window_request = pending;\n                S.window = (uintptr_t)record;\n"
              "                WORD(head + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;",
              "WORD(head + 0x28) = (uintptr_t)record;\n"
              "                WORD(GUI_WINDOW_HEAD) = (uintptr_t)record;\n"
              "                S.window_request = pending;\n                S.window = (uintptr_t)record;")),
            ("playback", playback, ("if (pending & 1u) S.ui.request = pending + 1u;\n    return 1;",
                                    "if (pending & 1u) S.ui.request = pending + 1u;\n    return 0;")),
            ("capture", capture, ("(b & 0x0Du) == 0x0Cu", "(b & 0x0Du) != 0")),
            ("q5_capture_polarity_inverted", jump_menu_entry,
             ("(b & 0x0Du) == 0x0Cu", "(b & 0x0Fu) == 0x0Du")),
            ("q5_lcd_disabled_inverted", jump_menu_entry,
             ("return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 0;",
              "return WORD(LCD_ON) == 1 && WORD(LCD_DISABLED) == 1;")),
            # JUMP full-control entry through Canon's Menu.
            ("jump_menu_not_requested", jump_menu_entry,
             ("rc1(R_GUI_MODE_REQ, 2u);", "(void)0;")),
            ("jump_opens_without_canon_menu", jump_menu_entry,
             ("(WORD(GUI_MODE) != 2u || !lcd_is_on() || !stock_allows_panel())", "(0)")),
            ("jump_close_stays_in_canon_menu", jump_menu_entry,
             ("rc1(R_GUI_MODE_REQ, 0);", "(void)0;")),
            ("jump_close_ignores_dismissal", jump_menu_entry,
             ("session == S.jump_request && session != S.dismissed &&", "session == S.jump_request &&")),
            ("jump_play_requests_idle", jump_menu_entry,
             ("        S.jump_request = 0;   /* Canon's own command", "        /* Canon's own command")),
            ("jump_internal_cmd_cancels", jump_menu_entry,
             ("    if ((pending & 1u) && pending == S.jump_request && !S.window && !is_menu_cmd(command))\n        return 1;\n",
              "")),
            ("draw_preemption", draw_preemption,
             ("if (!may_draw(pending, owned)) { S.blocked_draw = pending; break; }",
              "if (0) { S.blocked_draw = pending; break; }")),
            ("shutdown", shutdown, ("0x4040u", "0u")),
            ("guards_and_ownership", guards_and_ownership,
             ("!S.retired && (!manager_alive()", "0 && (!manager_alive()")),
            ("registration_race", registration_race,
             ("WORD(CTRL_PREFILTER) == (uintptr_t)expected", "((void)expected, 1)")),
            ("background_replacement", background_replacement,
             ("if (!manager_alive()) {",
              "if (!shooting_background(WORD(GUI_WINDOW_TAIL), 1)) {")),
            ("stock_modal", stock_modal,
             ("ok = mode == S.open_mode &&\n"
              "                 guest_window_matches(head, S.window, S.window_request) &&\n"
              "                 WORD(head + 0x28) == 0 && WORD(head + 0x2C) == u &&\n"
              "                 ram_object(u, sizeof(native_window)) && WORD(u + 0x28) == head;",
              "ok = head != 0 && u != 0;")),
            ("interleaving", interleaving,
             ("} else if (!can_open_head(pending, head, mode)) {",
              "} else if (pending != S.ui.request || !capture_idle()) {")),
            # Q5c display regressions: each assumption, restored alone, loses the panel.
            ("q5b_half_height_guard", jump_and_restore,
             ("return hh <= 1 && WORD(GUI_BACKGROUND)", "return hh == 0 && WORD(GUI_BACKGROUND)")),
            ("q5b_320_context", jump_and_restore,
             ("WORD(ctx + 4) != VIEW_STRIDE || WORD(ctx + 8) != VIEW_W ||\n"
              "        WORD(ctx + 0xC) != VIEW_ROWS",
              "WORD(ctx + 4) != 320 || WORD(ctx + 8) != 320 ||\n"
              "        WORD(ctx + 0xC) != 240")),
            ("full_height_rows", jump_and_restore,
             ("last = (unsigned)(y + h - 1) >> hh;",
              "last = (unsigned)(y + h - 1);")),
            ("q5b_palette_rule", jump_and_restore,
             ("ui", "if (e[0] <= fl) return 0;",
              "if (((void)fl, e[0] != 0 && e[0] != 0xFF)) return 0;")),
            ("lower_level_ink", jump_and_restore,
             ("ui", "unsigned fl = p < 2u ? 0xEFu : 0x3Fu",
              "unsigned fl = 0x3Fu")),
            # Q6/Q6b/Q7 interactive menu, neutral-chroma, MENU+DELETE, half-shutter, and loader controls.
            ("q6_green_info_palette", neutral_chroma_palette,
             ("ui", "mc = (p & 1u) ? 512u : 24u;", "mc = 512u;")),
            ("q6_ctrl_leaks_menu_to_canon", interactive_menu,
             ("ui", "if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {\n        u->request = pending + 1u;\n        return 0;",
              "if (cmd == CMD_JUMP || cmd == CMD_MENU || cmd == CMD_DELETE) {\n        u->request = pending + 1u;\n        return 1;")),
            ("q6_ctrl_not_detached_on_close", interactive_menu,
             ("ctrl_stack_op(0);\n        int rc = destroy_panel();",
              "int rc = destroy_panel();")),
            ("q6_keep_cr2_mutable", interactive_menu,
             ("ui", "static const uint8_t OPT_CNT[9]  = {14, 4,  3,  5,  1,",
              "static const uint8_t OPT_CNT[9]  = {14, 4,  3,  5,  2,")),
            ("q6b_half_shutter_ignored", menu_mode_and_half_shutter,
             ("(WORD(SHUTTER_STATE) & 7u) == 0", "1")),
            ("q6b_jump_opens_in_menu", menu_mode_and_half_shutter,
             ("(command == CMD_JUMP && mode == 0)", "(command == CMD_JUMP)")),
            ("q7_module_heap_leak", interactive_menu,
             ("if (rc > 0) { q7_unload_module(1); leave_jump_menu(session); }",
              "if (rc > 0) { q7_unload_module(0); leave_jump_menu(session); }")),
            ("q7_menu_does_not_cancel", develop_session,
             ("(req != u->request ? Q7_WHY_REQUEST : 0u) |", "0u |")),
            ("q7_lost_session_released", develop_session,
             ("    int restore = BYTE(CF_PROTECT_GEN) == S.cf_gen;\n", "    int restore = 1;\n")),
            # The per-call poll is the module's loss latch: taking LOST for GO lets the job read
            # the CR2s after Canon took the card. (Cleanup's close/remove guards are a second,
            # redundant layer, so mutating only one of them is an equivalent mutant.)
            ("q7_module_io_after_loss", develop_session,
             ("main", "    if (st == Q7_LOST) { io->lost = 1; return Q7_LOST; }",
              "    if (st == Q7_LOST) st = Q7_GO;")),
            ("q7_partial_output_kept", develop_session,
             ("main", "            else svc->remove(io->out_path);", "            else (void)0;")),
            # Q7b diagnostic record, card log and VIEW controls.
            ("q7b_why_bits_dropped", develop_session,
             ("if (why) return (int)(why | Q7_CANCEL);", "if (why) return Q7_CANCEL;")),
            ("q7b_diag_not_recorded", develop_session,
             ("main", "    if (st != Q7_GO) diag_event(io, st);", "    (void)0;")),
            ("q7b_card_log_not_saved", develop_session,
             ("main", "    if (u && (u->diag_flags & Q7D_UNSAVED)) save_diag(&g_io);", "    (void)u;")),
            ("q7b_view_not_painted", view_session,
             ("ui", "    if (q7_viewing) {\n        paint_view(dst, r, ink);", "    if (0) {\n        paint_view(dst, r, ink);")),
            ("q84_no_settings_palette", themed_view_session,
             ("main", "    svc->palette(theme_live);", "    (void)svc;")),
            ("q84_theme_drifts_from_spec", themed_view_session,
             ("main", "{166, 75, 161}", "{165, 75, 162}")),
            ("q84_multi_exp_shows_auto_size", interactive_menu,
             ("ui", "multi ? 2u : ", "0u ? 2u : ")),
            ("q84_no_color_view", themed_view_session,
             ("ui", "        if (q8_view_color_visible()) return VIEW_COLOR;", "        if (0) return VIEW_COLOR;")),
            ("six_tile_home_skipped", interactive_menu,
             ("ui", "static uint8_t g_open, g_row;", "static uint8_t g_open = 1, g_row;")),
            ("lv_film_set_ignored", interactive_menu,
             ("ui", "            u->lv_film = (uint8_t)!u->lv_film;", "            (void)0;")),
            # E1 Live View probe: armed by SET, run only inside Canon's sensor cleaning, once.
            ("lv_probe_set_ignored", lv_probe_session,
             ("ui", "            u->lv_probe = (uint8_t)!u->lv_probe;   /* E1: 0 or 1 */", "            (void)0;")),
            ("lv_probe_without_lock", lv_probe_session,
             ("if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) q7_run_develop(0);",
              "if (S.ui.lv_probe) q7_run_develop(0);")),
            ("lv_probe_display_gate", lv_probe_session,
             ("    if (S.ui.lv_probe & WORD(GUI_LOCK_FLAG)) return 1;\n", "")),
            ("lv_probe_not_one_shot", lv_probe_session,
             ("main", "    if (lv_probe) ctx->ui->lv_probe = 0;\n", "")),
            ("lv_probe_ignores_cancel", lv_probe_session,
             ("lvprobe", "if (WORD(LOCK_FLAG) != 1u || (WORD", "if ((WORD")),
            ("lv_probe_stop_needs_state", lv_probe_session,
             ("lvprobe", "    if (WORD(MAIN_STATE) != ST_FAILED) {",
              "    if (WORD(MAIN_STATE) & (ST_LIVE | ST_DEFERRED)) {")),
            ("lv_probe_close_after_loss", lv_probe_session,
             ("lvprobe", "if (f.fd >= 0 && held(&f, ctx) && svc->close(f.fd) != 0)", "if (f.fd >= 0 && svc->close(f.fd) != 0)")),
            ("lv_probe_create_after_loss", lv_probe_session,
             ("lvprobe", "        if (held(f, ctx)) f->fd = svc->create(path, 0x1A4);",
              "        f->fd = svc->create(path, 0x1A4);")),
            ("info_does_not_return_home", interactive_menu,
             ("ui", "        g_open = 0;              /* INFO: back to the tiles */", "        (void)0;")),
            ("q7b_view_dithered", view_session,
             ("ui", "p = (e >> 8) >= 8u ?", "p = (e >> 8) > ((tx ^ ty) & 15u) ?")),
            ("q8_lab_preview_dithered", lab_preview_session,
             ("lab", "packed[i] = (uint8_t)(q << 4 | q);",
              "packed[i] = (uint8_t)(q << 4 | (q ^ 1u));")),
            ("q7b_view_takes_oldest", view_session,
             ("main", "if (key > best_key) { best_key = key;", "if (!best_key || key < best_key) { best_key = key;")),
            # Q7c clock-tick coexistence and non-blanket controls.
            ("q7c_clock_tick_cancels_develop", clock_tick_coexistence,
             ("if (command == CMD_CLOCK_TICK) return 1;",
              "if (0 && command == CMD_CLOCK_TICK) return 1;")),
            ("q7c_clock_tick_leaks_to_canon", clock_tick_coexistence,
             ("ui", "if (cmd == CMD_CLOCK_TICK) return 0;",
              "if (0 && cmd == CMD_CLOCK_TICK) return 0;")),
            ("q7c_clock_tick_blanket_06", clock_tick_coexistence,
             ("if (command == CMD_CLOCK_TICK) return 1;",
              "if ((command & 0xFFu) == 6u) return 1;")),
            # Q8 Develop Lab: Canon's DCF routines assert on a NULL manager; JPEG-only is named.
            ("q8_lab_skips_manager_check", lab_session,
             ("main", "    if (!WORD(DCF_MANAGER)) return -1;", "    (void)0;")),
            ("q8_lab_noraw_not_reported", lab_session,
             ("main", "    if (!has_cr2) return has_jpg ? Q8_E_NORAW : Q8_E_PHOTO;",
              "    if (!has_cr2) return Q8_E_PHOTO;")),
            ("q8_lab_skips_dirty_repaint", lab_preview_session,
             ("    if (u->menu_dirty) repaint_panel(req);",
              "    (void)0;")),
            ("q8_lab_allows_unpainted_set", lab_preview_session,
             ("main", "            if (q8_lab.painted_gen != gen) { rc = Q8_E_DISPLAY; break; }",
              "            (void)gen;")),
            # JUMP owns the whole screen; the Lab's FULL colour lives on Canon's image plane.
            ("jump_leaves_canon_margin", interactive_menu,
             ("ui", "        fill_bytes(a->dst, LEFT, edge);\n", "")),
            ("lab_full_opaque_overlay", lab_preview_session,
             ("main", "if (full) g_lab.yuv[2u * 4u] = 0x00u;", "if (full) (void)0;")),
            ("lab_color16_keeps_plane", lab_preview_session,
             ("main", "if (!full && svc->image && svc->image(NULL) != 0)", "if (0)")),
            ("lab_plane_not_restored", lab_preview_session,
             ("main", "    if (svc->image && svc->image(NULL) != 0) plane_raw = NULL;", "    (void)0;")),
            ("lab_keeps_stale_saved_frame", lab_preview_session,
             ("main", " || WORD(PLANE_ADDR) != g_plane.ours;", ";")),
            ("lab_restores_over_canon_frame", lab_preview_session,
             ("main", "if (WORD(PLANE_ADDR) == g_plane.ours) {", "if (1) {")),
            ("q7_skip_icache_inv", interactive_menu,
             ("rc0(R_DC_CLEAN_ALL);\n            rc0(R_IC_INV_ALL);",
              "rc0(R_DC_CLEAN_ALL);")),
        ]
        dirs = [directory / f"build{i}" for i in range(len(controls) + 6)]
        for path in dirs:
            path.mkdir()
        mod_a, mod_b = dirs[0] / "mod", dirs[1] / "mod"
        mod_a.mkdir()
        mod_b.mkdir()
        eng_a = build_module(mod_a)
        eng_b = build_module(mod_b)
        assert eng_a == eng_b, "SL/ENGINE.BIN did not reproduce byte-for-byte"
        built = build(dirs[0], pair_dir=mod_a)
        if args.only:
            selected = set(args.only)
            named_cases = {case.__name__: case for case in cases + (lv_probe_diag,)}
            named_controls = {name: (case, mutation) for name, case, mutation in controls}
            named_controls["lv_probe_diag_skips_gate"] = (lv_probe_diag, ("    DIAG(3);\n", ""))
            assert selected <= set(named_cases) | set(named_controls), f"unknown checks {selected}"
            for name in args.only:
                if name in named_cases:
                    named_cases[name](rom, built)
                    print(f"PASS {name}")
                else:
                    case, mutation = named_controls[name]
                    out = directory / name
                    out.mkdir()
                    require_rejection(case, name, rom, build(out, mutation, pair_dir=mod_a))
            return 0
        built2 = build(dirs[1], pair_dir=mod_b)
        assert built[0] == built2[0], "r78.bin did not reproduce byte-for-byte"
        assert built[1] == built2[1], "r78.elf did not reproduce byte-for-byte"
        assert built[2] == built2[2] and built[3] == built2[3], "symbols/.su did not reproduce"
        for case in cases:
            case(rom, built)
            print(f"PASS {case.__name__}")

        # Build-time stack gate control: a 192-byte local buffer must fail build.sh.
        require_build_rejection(
            "stack_frame_budget", dirs[2],
            ("    uint32_t pending;\n    S.tick_count++;\n",
             "    volatile uint8_t pad[192];\n    pad[S.tick_count & 191u] = 1;\n"
             "    uint32_t pending;\n    S.tick_count += pad[0];\n"),
            pair_dir=mod_a)
        # Build-time ARMv5TE ROM-boundary control: tail-calling ROM must fail build.sh.
        require_build_rejection(
            "arm_rom_boundary_gate", dirs[3],
            ("static ARM_ROM unsigned lock_irq(void)",
             "static NOINLINE unsigned lock_irq(void)"),
            pair_dir=mod_a)

        # Mutate only the mapped copies. The source firmware file stays read-only.
        require_rejection(jump_and_restore, "dispatch bypasses the observer",
                          keys.patch(rom, 0xFF90F438, 0xE3A00001), built)
        require_rejection(jump_and_restore, "window deletion skips stock repaint",
                          keys.patch(rom, 0xFF92F984, 0xE1A00000), built)
        for path, (name, case, mutation) in zip(dirs[4:4 + len(controls)], controls, strict=True):
            require_rejection(case, name, rom, build(path, mutation, pair_dir=mod_a))
        code, elf, symbols, su, eng = built
        version = subprocess.check_output([os.getenv("CROSS", "arm-none-eabi-") + "gcc",
                                           "--version"], text=True, timeout=10).splitlines()[0]
        print(f"{version}")
        print(f"reproduced BIN {len(code)} B (SHA-256 {hashlib.sha256(code).hexdigest()})")
        print(f"reproduced ELF {len(elf)} B (SHA-256 {hashlib.sha256(elf).hexdigest()})")
        print(f"reproduced ENGINE.BIN {len(eng)} B (SHA-256 {hashlib.sha256(eng).hexdigest()})")
        print(f"load + BSS {symbols['_bss_end'] - symbols['_start']} B / 8192 B reserve")
        print("static stack worst frame:", max((v[0], k) for k, v in su.items()),
              f"draw_panel={su['draw_panel'][0]} B draw_panel_body={su['draw_panel_body'][0]} B "
              f"observe_command={su['observe_command'][0]} B menu_controller={su['menu_controller'][0]} B "
              f"q7_check={su['q7_check'][0]} B sl_task={su['sl_task'][0]} B "
              f"sl_r78_30d_step={su['sl_r78_30d_step'][0]} B")
        print(f"dynamic stack peaks: sl_task={STACK_PEAKS['sl_task']} B / {TASK_STACK_SIZE - VX_NAME_RESERVE} B "
              f"(headroom {TASK_STACK_SIZE - VX_NAME_RESERVE - STACK_PEAKS['sl_task']} B), "
              f"ctrl_observer={STACK_PEAKS['ctrl_observer']} B, gui_draw={STACK_PEAKS['gui_draw']} B")
        print(f"PASS {len(cases)} scenario groups, {len(controls) + 4} controls rejected")


if __name__ == "__main__":
    main()
