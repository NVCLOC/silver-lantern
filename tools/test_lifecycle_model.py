#!/usr/bin/env python3
"""Tests for lifecycle_model.py. Each positive scenario has a negative control: the same
scenario with one design choice removed must fail. Recovery is never assumed: every scenario
whose outcome depends on the unverified bootloader runs against each Boot variant, and the
tests pin which variants and steps do NOT recover. All [HOST], synthetic, no camera data.
Usage: python3 tools/test_lifecycle_model.py
GPLv2. Part of Silver Lantern.
"""
import os, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lifecycle_model import (ADJ, ARMED, BOOTS, CANON_FW, Card, FACTORY_PARAM, FLAG_OFF, FLAG_ON, PARAM_SIZE,
                             SL_BIN, SL_FIR, STUB, ZERO, Boot, Camera, Policy, Power,
                             PowerLoss, erase_step, install, interrupted, recover, replay,
                             uninstall)

HANG_FIRST = Boot(True, "hang")   # armed marker read first, MPU never answers (B-R2)


def installed(**kw):
    cam = Camera(**kw)
    assert install(cam, Power()) == "ok"
    return cam


def clean(t, cam):
    """Stock restored: whole parameter area exact, marker 0, card no longer boots SL."""
    t.assertEqual(cam.flash.read(0, PARAM_SIZE), bytes(cam.expected))
    t.assertFalse(cam.card.bootable)
    t.assertEqual(cam.card.files, {"SL.FIR": SL_FIR})


def failures(mk, fn, action, want, torn=None):
    """Power lost at every step of `fn`, then the operator's recovery. Returns {step: result}
    for every step that does not end in `want` with Canon's data intact."""
    bad = {}
    for k, cam in interrupted(mk, fn, torn):
        r = recover(cam, action)
        if r != want or not cam.canon_intact():
            bad[k] = r
    return bad


def expected_failures(boot, torn, e):
    """The steps that do not recover. e = erase step, e+1 = the marker word's program step.
    'zero': an erase stopped after preprogramming leaves marker 0 and flag 0, so neither L2
    nor the stub runs and Canon finds sector 0 zeroed, under every bootloader."""
    bad = {}
    if torn == "zero":
        bad[e] = "canon-fault"
    if boot == HANG_FIRST:
        bad[e + 1] = "hang"                 # erased, marker not yet programmed: armed
        if torn == "half":
            bad[e] = "hang"                 # half-erased: marker reads armed
    return bad


class Oracle(unittest.TestCase):
    def test_canon_intact_ignores_marker_and_flag_only(self):
        cam = installed()
        self.assertEqual(cam.flag(), FLAG_ON)
        self.assertTrue(cam.canon_intact())
        cam.flash.mem[ADJ] ^= 1                      # control: one adjustment byte
        self.assertFalse(cam.canon_intact())
        self.assertEqual(cam.power_on(), "canon-fault")  # SL never rewrites Canon's data
        cam.flash.mem[ADJ] ^= 1
        cam.flash.mem[100] ^= 1                      # control: sector-0 per-body byte (FM15)
        self.assertEqual(cam.power_on(), "canon-fault")
        cam.flash.mem[100] ^= 1
        cam.main_fw = cam.main_fw[:-1]               # control: main firmware damaged
        self.assertEqual(cam.power_on(), "canon-fault")

    def test_layout_matches_38ad36c(self):
        cam = Camera()
        self.assertEqual(cam.flash.block, 0x2000)    # R10: 8 KB bottom sectors
        self.assertEqual(cam.marker(), ZERO)         # R1: 0 = boot the main firmware
        self.assertNotEqual(cam.blk()[8:], b"\xff" * (0x2000 - 8))  # FM15: sector 0 holds data
        self.assertNotEqual(Camera(body=1).flash.read(ADJ, 16), cam.flash.read(ADJ, 16))


class NormalStartup(unittest.TestCase):
    def test_stock(self):
        for boot in BOOTS:
            cam = Camera(boot=boot)
            self.assertEqual(cam.power_on(), "canon")
            self.assertEqual(cam.flag(), FLAG_OFF)

    def test_installed_runs_sl_alongside_canon(self):
        for boot in BOOTS:
            cam = installed(boot=boot)
            self.assertEqual(cam.power_on(), "canon+sl")
            self.assertEqual(cam.power_on(), "canon+sl")
            self.assertTrue(cam.canon_intact())
            self.assertEqual(cam.marker(), ZERO)
            self.assertNotIn("BOOTING", cam.card.files)

    def test_card_removed_or_not_bootable_boots_stock(self):   # U2
        cam = installed()
        cam.card.present = False
        self.assertEqual(cam.power_on(), "canon")
        cam.card.present, cam.card.bootable = True, False
        self.assertEqual(cam.power_on(), "canon")

    def test_install_refused_on_other_firmware(self):
        cam = Camera(version="1.0.5")
        with self.assertRaises(RuntimeError):
            install(cam, Power())
        self.assertEqual(cam.card.files, {"SL.FIR": SL_FIR})
        self.assertEqual(cam.flash.read(0, PARAM_SIZE), FACTORY_PARAM)

    def test_install_refused_while_canon_update_pending(self):
        cam = Camera(boot=Boot(True, "none"))
        try:
            cam.canon_fir_update(Power(40))          # leaves the marker armed (R1)
        except PowerLoss:
            pass
        before = cam.flash.read(0, PARAM_SIZE)
        self.assertEqual(install(cam, Power()), "refused")
        self.assertEqual(cam.flash.read(0, PARAM_SIZE), before)


class SLInitFailure(unittest.TestCase):
    def test_error_falls_back_to_canon(self):
        cam = installed(sl_init="error")
        self.assertEqual(cam.power_on(), "canon")
        self.assertTrue(cam.canon_intact())
        self.assertNotIn("BOOTING", cam.card.files)

    def test_sl_cannot_write_flash(self):
        cam = installed(sl_init="flash-write")
        before = cam.flash.read(0, PARAM_SIZE)
        self.assertEqual(cam.power_on(), "canon")
        self.assertEqual(cam.flash.read(0, PARAM_SIZE), before)
        self.assertTrue(cam.flash.writable)

    def test_hang_is_quarantined_on_next_boot(self):
        cam = installed(sl_init="hang")
        self.assertEqual(cam.power_on(), "hang")
        self.assertEqual(cam.power_on(), "canon")     # battery pull
        self.assertEqual(cam.power_on(), "canon")     # sticky: SL.BIN moved to SL.BAD
        self.assertIn("SL.BAD", cam.card.files)
        self.assertTrue(cam.canon_intact())

    def test_control_hang_without_boot_marker(self):
        cam = installed(sl_init="hang", policy=Policy(boot_marker=False))
        self.assertEqual([cam.power_on() for _ in range(3)], ["hang"] * 3)
        cam.card.present = False                      # only way out: U2
        self.assertEqual(cam.power_on(), "canon")

    def test_corrupt_sl_image_skipped(self):
        cam = installed()
        cam.card.files["SL.BIN"] = SL_BIN[:-7]
        self.assertEqual(cam.power_on(), "canon")

    def test_control_corrupt_sl_image_without_validation(self):
        cam = installed(policy=Policy(validate=False))
        cam.card.files["SL.BIN"] = SL_BIN[:-7]
        self.assertEqual(cam.power_on(), "hang")

    def test_damaged_autoexec_hangs_until_card_removed(self):   # U3, U2
        cam = installed()
        cam.card.files["AUTOEXEC.BIN"] = STUB[:100]
        self.assertEqual(cam.power_on(), "hang")
        cam.card.present = False
        self.assertEqual(cam.power_on(), "canon")


class InterruptedInstall(unittest.TestCase):
    """Power lost at every install step (clean and torn), then battery pulls and a rerun of
    install from the menu. The failures are pinned, not assumed away."""
    def check(self, torn):
        for boot in BOOTS:
            mk = lambda: Camera(boot=boot)
            e = erase_step(mk, install)
            with self.subTest(boot=boot, torn=torn):
                self.assertEqual(failures(mk, install, install, "canon+sl", torn),
                                 expected_failures(boot, torn, e))

    def test_clean_power_loss(self):
        self.check(None)

    def test_torn_writes(self):
        self.check("half")

    def test_torn_erase_preprogrammed_is_unrecoverable(self):
        self.check("zero")

    def test_control_9abd8ab_page_order_widens_armed_window(self):
        """Programming the whole flag page last (the 9abd8ab design) keeps the marker, which
        shares that page (R1), armed through every program step: under a bootloader that
        hangs on an armed marker, each of them is unrecoverable instead of one."""
        mk = lambda: Camera(boot=HANG_FIRST, policy=Policy(order="page0-last"))
        e = erase_step(mk, install)
        bad = failures(mk, install, install, "canon+sl")
        self.assertEqual(bad, {k: "hang" for k in range(e + 1, e + 33)})

    def test_control_without_journal(self):
        mk = lambda: Camera(boot=Boot(False, "fir"), policy=Policy(journal=False))
        bad = failures(mk, install, install, "canon+sl")
        self.assertGreater(len(bad), 30)
        self.assertIn("canon-fault", bad.values())

    def test_double_fault_during_repair(self):
        """Second power loss at every step of the boot that repairs the block, through the
        stub (disk first) and through L2 (marker first)."""
        for boot in (Boot(False, "fir"), Boot(True, "fir"), Boot(True, "none")):
            mk = lambda: Camera(boot=boot)
            e = erase_step(mk, install)
            for k in (e + 1, e + 2, e + 17):          # erased; marker programmed; mid-pages
                cam = mk()
                self.assertRaises(PowerLoss, install, cam, Power(k))
                snap = (bytes(cam.flash.mem), dict(cam.card.files), cam.card.bootable)
                q = Power()
                cam.power_on(q)
                self.assertTrue(q.erases)             # this boot really rewrites the block
                for j in range(q.ticks):
                    cam = mk()
                    cam.flash.mem[:], cam.card.bootable = snap[0], snap[2]
                    cam.card.files = dict(snap[1])
                    self.assertRaises(PowerLoss, cam.power_on, Power(j))
                    self.assertEqual(recover(cam, install), "canon+sl",
                                     "%s k=%d j=%d" % (boot, k, j))
                    self.assertTrue(cam.canon_intact())


class MissingRecoveryEntry(unittest.TestCase):
    """The journal is only useful if something runs it: the stub (boot disk) or SL.FIR (L2)."""
    def mid_rewrite(self, boot, extra=5):
        cam = Camera(boot=boot)
        k = erase_step(lambda: Camera(boot=boot), install) + extra
        self.assertRaises(PowerLoss, install, cam, Power(k))
        self.assertEqual(cam.marker(), ZERO if extra > 1 else ARMED)  # marker word programmed?
        self.assertEqual(cam.flag(), FLAG_ON)         # flag word still erased
        return cam

    def test_card_removed(self):
        for boot in BOOTS:
            cam = self.mid_rewrite(boot)
            cam.card.present = False
            self.assertEqual(recover(cam, install), "canon-fault")   # no menu, no entry
            cam.card.present = True
            self.assertEqual(recover(cam, install), "canon+sl")
            self.assertTrue(cam.canon_intact())

    def test_autoexec_missing_until_restored_from_a_pc(self):
        for boot in BOOTS:
            cam = self.mid_rewrite(boot)
            del cam.card.files["AUTOEXEC.BIN"]
            self.assertEqual(recover(cam, install), "canon-fault")
            cam.card.files["AUTOEXEC.BIN"] = STUB      # operator restores it on a PC
            self.assertEqual(recover(cam, install), "canon+sl")

    def test_journal_missing_is_terminal(self):
        """No journal, no backup (B-R3): the stub runs but has nothing to restore from."""
        for boot in BOOTS:
            cam = self.mid_rewrite(boot)
            del cam.card.files["PENDING.BIN"]
            self.assertEqual(recover(cam, install), "canon-fault")
            self.assertEqual(recover(cam, install), "canon-fault")
            self.assertFalse(cam.canon_intact())

    def test_armed_marker_without_a_fir_on_the_card(self):
        cam = self.mid_rewrite(Boot(True, "fir"), extra=1)
        self.assertEqual(cam.marker(), ARMED)
        del cam.card.files["SL.FIR"]
        self.assertEqual(recover(cam, install), "hang")   # L2 has nothing to load
        cam.card.files["SL.FIR"] = SL_FIR
        self.assertEqual(recover(cam, install), "canon+sl")

    def test_armed_marker_when_l2_hangs(self):
        cam = self.mid_rewrite(HANG_FIRST, extra=1)
        for _ in range(3):
            self.assertEqual(recover(cam, install), "hang")
        cam.card.present = False                      # card removal does not help either
        self.assertEqual(recover(cam, install), "hang")


class StaleJournal(unittest.TestCase):
    def test_unfinished_journal_is_dropped_without_flash_write(self):
        cam = Camera()
        k = erase_step(Camera, install) - 3           # inside the PENDING.TMP write
        self.assertRaises(PowerLoss, install, cam, Power(k, "half"))
        self.assertIn("PENDING.TMP", cam.card.files)
        q = Power()
        self.assertEqual(replay(cam, q), "none")
        self.assertEqual(q.erases, [])
        self.assertNotIn("PENDING.TMP", cam.card.files)
        self.assertEqual(cam.flash.read(0, PARAM_SIZE), FACTORY_PARAM)

    def test_finished_rewrite_journal_is_dropped_without_flash_write(self):
        cam = Camera()
        p = Power()
        install(Camera(), p)
        self.assertRaises(PowerLoss, install, cam, Power(p.ticks - 1))   # the final delete
        q = Power()
        self.assertEqual(replay(cam, q), "done")
        self.assertEqual(q.erases, [])

    def card_from_body_a_in_body_b(self, policy):
        a = Camera()
        self.assertRaises(PowerLoss, install, a, Power(erase_step(Camera, install) + 5))
        b = installed(body=1, policy=policy)
        b.card.files["PENDING.BIN"] = a.card.files["PENDING.BIN"]
        return b

    def test_journal_from_another_body_is_refused(self):
        b = self.card_from_body_a_in_body_b(Policy())
        self.assertEqual(b.power_on(), "canon+sl")
        self.assertTrue(b.canon_intact())
        self.assertIn("PENDING.OLD", b.card.files)    # kept for inspection, never replayed

    def test_control_journal_from_another_body_without_check(self):
        b = self.card_from_body_a_in_body_b(Policy(stale_check=False))
        self.assertEqual(b.power_on(), "canon-fault")  # body A's sector 0 written into B

    def canon_update_after_journal(self, policy):
        """Install's final journal delete is lost; later Canon's own update is interrupted in
        the main firmware, leaving the marker armed (FM6). Bootloader: boot disk first."""
        cam = Camera(boot=Boot(False, "fir"), policy=policy)
        p = Power()
        install(Camera(), p)
        self.assertRaises(PowerLoss, install, cam, Power(p.ticks - 1))
        cam.card.files["CANON.FIR"] = b"official 1.0.6"
        self.assertRaises(PowerLoss, cam.canon_fir_update, Power(40))
        self.assertEqual(cam.marker(), ARMED)
        self.assertEqual(cam.power_on(), "canon-fault")   # stub runs; main fw partial
        cam.card = Card({"CANON.FIR": b"official 1.0.6"})   # operator: card without SL
        return recover(cam, None), cam

    def test_stale_journal_does_not_disarm_canon_marker(self):
        r, cam = self.canon_update_after_journal(Policy())
        self.assertEqual(r, "canon")                  # L2 re-ran Canon's FIR
        self.assertEqual(cam.main_fw, CANON_FW)

    def test_control_stale_journal_replayed_bricks(self):
        r, cam = self.canon_update_after_journal(Policy(stale_check=False))
        self.assertEqual(cam.marker(), ZERO)          # replay cleared Canon's marker
        self.assertEqual(r, "canon-fault")            # FM10: no known way back


class UnsuccessfulRestoration(unittest.TestCase):
    def stuck(self, cam):
        cam.flash.stuck[0x100] = 0xFF                 # a cell that no longer programs
        self.assertNotEqual(cam.expected[0x100], 0xFF)

    def test_uninstall_on_faulty_flash_reports_failure_and_keeps_entry(self):
        cam = installed()
        self.stuck(cam)
        self.assertEqual(uninstall(cam, Power()), "failed")
        self.assertEqual(cam.flag(), FLAG_ON)         # flag word not programmed: entry kept
        self.assertTrue(cam.card.bootable)
        self.assertIn("PENDING.BIN", cam.card.files)
        self.assertIn("UNINSTALL", cam.card.files)
        self.assertEqual(recover(cam, uninstall), "canon-fault")   # every boot retries, fails
        self.assertIn("PENDING.BIN", cam.card.files)
        cam.flash.stuck.clear()                       # only a repaired part ends it
        self.assertEqual(recover(cam, None), "canon")
        clean(self, cam)

    def test_control_uninstall_without_verify_reports_false_success(self):
        cam = installed(policy=Policy(verify=False))
        self.stuck(cam)
        self.assertEqual(uninstall(cam, Power()), "ok")
        self.assertFalse(cam.canon_intact())
        self.assertNotIn("PENDING.BIN", cam.card.files)   # evidence and retry entry gone
        self.assertEqual(recover(cam, None), "canon-fault")

    def test_replay_on_faulty_flash_never_claims_success(self):
        cam = Camera(boot=Boot(False, "fir"))
        self.assertRaises(PowerLoss, install, cam, Power(erase_step(Camera, install) + 5))
        self.stuck(cam)
        for _ in range(3):
            self.assertEqual(cam.power_on(), "canon-fault")
            self.assertIn("PENDING.BIN", cam.card.files)

    def test_canon_update_with_silent_fault_is_terminal(self):   # FM9, R12
        for boot in BOOTS:
            cam = Camera(boot=boot)
            cam.card.files["CANON.FIR"] = b"official 1.0.6"
            cam.canon_fir_update(Power(), fault=True)
            self.assertEqual(cam.marker(), ZERO)      # cleared anyway
            self.assertEqual(recover(cam, lambda c, p: c.canon_fir_update(p)), "canon-fault")

    def test_damaged_main_firmware_with_marker_clear_has_no_way_back(self):   # FM10
        for boot in BOOTS:
            cam = Camera(boot=boot)
            cam.card.files["CANON.FIR"] = b"official 1.0.6"
            cam.main_fw = cam.main_fw[:-1]
            self.assertEqual(recover(cam, lambda c, p: c.canon_fir_update(p)), "canon-fault")

    def test_interrupted_canon_update_depends_on_bootloader(self):   # FM6, U8
        want = {Boot(True, "fir"): "canon", Boot(False, "fir"): "canon",
                Boot(True, "hang"): "hang", Boot(False, "hang"): "hang",
                Boot(True, "none"): "canon-fault"}
        for boot in BOOTS:
            cam = Camera(boot=boot)
            cam.card.files["CANON.FIR"] = b"official 1.0.6"
            self.assertRaises(PowerLoss, cam.canon_fir_update, Power(40))
            self.assertEqual(recover(cam, None), want[boot], boot)


class StockRestoration(unittest.TestCase):
    def test_uninstall(self):
        for boot in BOOTS:
            cam = installed(boot=boot)
            self.assertEqual(uninstall(cam, Power()), "ok")
            self.assertEqual(cam.power_on(), "canon")
            clean(self, cam)

    def test_canon_settings_survive_install_and_uninstall(self):
        cam = installed()
        cam.canon_save_setting(0x4100, b"user setting")
        self.assertEqual(cam.power_on(), "canon+sl")
        uninstall(cam, Power())
        self.assertEqual(cam.power_on(), "canon")
        self.assertEqual(cam.flash.read(0x4100, 12), b"user setting")
        clean(self, cam)

    def check(self, torn):
        for boot in BOOTS:
            mk = lambda: installed(boot=boot)
            e = erase_step(mk, uninstall)
            bad = {}
            for k, cam in interrupted(mk, uninstall, torn):
                r = recover(cam, uninstall)
                if r != "canon" or cam.flash.read(0, PARAM_SIZE) != bytes(cam.expected) \
                        or cam.card.bootable or set(cam.card.files) != {"SL.FIR"}:
                    bad[k] = r
            with self.subTest(boot=boot, torn=torn):
                self.assertEqual(bad, expected_failures(boot, torn, e))

    def test_interrupted_uninstall(self):
        self.check(None)

    def test_interrupted_uninstall_torn(self):
        self.check("half")

    def test_interrupted_uninstall_torn_erase_preprogrammed(self):
        self.check("zero")

    def test_control_canon_page_order(self):
        """Ascending pages put the flag word (OFF) in the first page: an interruption leaves no
        entry and an erased sector 0."""
        mk = lambda: installed(boot=Boot(False, "fir"), policy=Policy(order="ascending"))
        bad = failures(mk, uninstall, uninstall, "canon")
        self.assertGreater(len(bad), 25)
        self.assertEqual(set(bad.values()), {"canon-fault"})

    def test_control_without_journal(self):
        mk = lambda: installed(boot=Boot(False, "fir"), policy=Policy(journal=False))
        self.assertGreater(len(failures(mk, uninstall, uninstall, "canon")), 25)

    def test_canon_fir_keeps_flag(self):
        cam = installed()
        cam.canon_fir_update(Power())                 # sector 0 block copy, twice (R1, R2)
        self.assertEqual(cam.flag(), FLAG_ON)
        self.assertEqual(cam.marker(), ZERO)
        self.assertEqual(cam.power_on(), "canon+sl")   # FIR alone is not a restoration
        uninstall(cam, Power())
        self.assertEqual(cam.power_on(), "canon")
        clean(self, cam)


if __name__ == "__main__":
    unittest.main(verbosity=1)
