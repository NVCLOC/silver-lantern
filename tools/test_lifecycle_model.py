#!/usr/bin/env python3
"""Tests for lifecycle_model.py. Each positive scenario has a negative control: the same
scenario with one design choice removed must fail. All [HOST], synthetic, no camera data.
Usage: python3 tools/test_lifecycle_model.py
GPLv2. Part of Silver Lantern.
"""
import os, sys, unittest
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from lifecycle_model import (ADJ, FACTORY_PARAM, FLAG_OFF, FLAG_ON, PARAM_SIZE, SL_BIN,
                             STUB, Camera, Policy, Power, PowerLoss, install, interrupted,
                             recover, uninstall)

ISOLATED, SHARED = 0x2000, 0x10000   # flag alone in 8 KB, or sharing 64 KB with adj. data


def fresh(**kw):
    return Camera(**kw)


def installed(**kw):
    cam = Camera(**kw)
    install(cam, Power())
    return cam


def clean(t, cam):
    """Stock restored: whole parameter area factory-exact, card no longer boots SL."""
    t.assertEqual(cam.flash.read(0, PARAM_SIZE), bytes(cam.expected))
    t.assertFalse(cam.card.bootable)
    t.assertEqual(cam.card.files, {})


class Oracle(unittest.TestCase):
    def test_canon_intact_ignores_flag_only(self):
        cam = installed()
        self.assertEqual(cam.flag(), FLAG_ON)
        self.assertTrue(cam.canon_intact())
        cam.flash.mem[ADJ] ^= 1                      # control: one adjustment byte
        self.assertFalse(cam.canon_intact())
        self.assertEqual(cam.power_on(), "canon-fault")  # SL never rewrites Canon's data
        cam.flash.mem[ADJ] ^= 1
        cam.main_fw = cam.main_fw[:-1]               # control: main firmware damaged
        self.assertEqual(cam.power_on(), "canon-fault")


class NormalStartup(unittest.TestCase):
    def test_stock(self):
        cam = fresh()
        self.assertEqual(cam.power_on(), "canon")
        self.assertEqual(cam.flag(), FLAG_OFF)

    def test_installed_runs_sl_alongside_canon(self):
        cam = installed()
        self.assertEqual(cam.power_on(), "canon+sl")
        self.assertEqual(cam.power_on(), "canon+sl")
        self.assertTrue(cam.canon_intact())
        self.assertNotIn("BOOTING", cam.card.files)

    def test_card_removed_or_not_bootable_boots_stock(self):   # U2
        cam = installed()
        cam.card.present = False
        self.assertEqual(cam.power_on(), "canon")
        cam.card.present, cam.card.bootable = True, False
        self.assertEqual(cam.power_on(), "canon")

    def test_install_refused_on_other_firmware(self):
        cam = fresh(version="1.0.5")
        with self.assertRaises(RuntimeError):
            install(cam, Power())
        self.assertEqual(cam.card.files, {})
        self.assertEqual(cam.flash.read(0, PARAM_SIZE), FACTORY_PARAM)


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
    def sweep(self, block, policy=Policy()):
        """Power lost at every install step, then battery pull + rerun install."""
        out = []
        for k, cam in interrupted(lambda: fresh(block=block, policy=policy), install):
            out.append((k, recover(cam, install), cam))
        return out

    def assert_converges(self, block):
        out = self.sweep(block)
        self.assertGreater(len(out), block // 256)
        for k, r, cam in out:
            self.assertEqual(r, "canon+sl", "step %d" % k)
            self.assertTrue(cam.canon_intact(), "step %d" % k)
            self.assertEqual(cam.flag(), FLAG_ON)

    def test_isolated_block(self):
        self.assert_converges(ISOLATED)

    def test_shared_block(self):
        self.assert_converges(SHARED)

    def test_control_shared_block_without_journal(self):
        bad = [k for k, r, _ in self.sweep(SHARED, Policy(journal=False)) if r != "canon+sl"]
        self.assertTrue(bad)

    def test_double_fault_during_stub_repair(self):
        """Second power loss at every step of the boot that repairs an erased block."""
        mk = lambda: fresh(block=SHARED)
        p = Power()
        install(mk(), p)
        erase = p.ticks - SHARED // 256 - 2           # last steps: erase, pages, unjournal
        for k in (erase + 1, erase + 2, erase + 128):   # erased; first page; mid-program
            cam = mk()
            self.assertRaises(PowerLoss, install, cam, Power(k))
            snap = (bytes(cam.flash.mem), dict(cam.card.files), cam.card.bootable)
            q = Power()
            cam.power_on(q)
            self.assertGreater(q.ticks, SHARED // 256)  # this boot really rewrites the block
            for j in range(q.ticks):
                cam = mk()
                cam.flash.mem[:], cam.card.bootable = snap[0], snap[2]
                cam.card.files = dict(snap[1])
                self.assertRaises(PowerLoss, cam.power_on, Power(j))
                self.assertEqual(recover(cam, install), "canon+sl", "k=%d j=%d" % (k, j))
                self.assertTrue(cam.canon_intact())


class StockRestoration(unittest.TestCase):
    def test_uninstall(self):
        cam = installed()
        uninstall(cam, Power())
        self.assertEqual(cam.power_on(), "canon")
        clean(self, cam)

    def test_canon_settings_survive_install_and_uninstall(self):
        cam = installed(block=SHARED)
        cam.canon_save_setting(0x4100, b"user setting")
        self.assertEqual(cam.power_on(), "canon+sl")
        uninstall(cam, Power())
        self.assertEqual(cam.power_on(), "canon")
        self.assertEqual(cam.flash.read(0x4100, 12), b"user setting")
        clean(self, cam)

    def sweep(self, block, policy=Policy()):
        out = []
        for k, cam in interrupted(lambda: installed(block=block, policy=policy), uninstall):
            out.append((k, recover(cam, uninstall), cam))
        return out

    def test_interrupted_uninstall_isolated(self):
        for k, r, cam in self.sweep(ISOLATED):
            self.assertEqual(r, "canon", "step %d" % k)
            clean(self, cam)

    def test_interrupted_uninstall_shared(self):
        for k, r, cam in self.sweep(SHARED):
            self.assertEqual(r, "canon", "step %d" % k)
            clean(self, cam)

    def test_control_shared_block_flag_programmed_first(self):
        bad = [k for k, r, _ in self.sweep(SHARED, Policy(flag_last=False)) if r != "canon"]
        self.assertTrue(bad)

    def test_control_shared_block_without_journal(self):
        bad = [k for k, r, _ in self.sweep(SHARED, Policy(journal=False)) if r != "canon"]
        self.assertTrue(bad)

    def test_canon_fir_does_not_clear_flag(self):
        cam = installed()
        cam.canon_fir_update(Power())
        self.assertEqual(cam.flag(), FLAG_ON)
        self.assertEqual(cam.power_on(), "canon+sl")   # FIR alone is not a restoration
        uninstall(cam, Power())
        self.assertEqual(cam.power_on(), "canon")
        clean(self, cam)

    def test_canon_fir_restores_main_firmware(self):
        cam = fresh()
        cam.main_fw = cam.main_fw[:-1]
        self.assertEqual(cam.power_on(), "canon-fault")
        cam.canon_fir_update(Power())                  # U8: reachable from a faulted camera
        self.assertEqual(cam.power_on(), "canon")


if __name__ == "__main__":
    unittest.main(verbosity=1)
