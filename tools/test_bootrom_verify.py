"""Host regression tests with synthetic windows and captured probe landmarks."""

import hashlib
from struct import pack_into
from tempfile import TemporaryFile
import unittest
import zlib

from bootrom_verify import identify, mismatch


def sample():
    sectors = (0x1E54, 0x1EE9, 0x1F8B, 0x1F56, 0x1F44, 0x1F6F, 0x1F26, 0x0A9F)
    window = bytearray(b"".join(bytes(used) + b"\xff" * (8192 - used) for used in sectors))
    for off, word in [(0, 0xE59FF018), (0x20, 0xFFFF0044), (0x234, 0xE3A00502),
                      (0x238, 0xE1A0F000), (0x518, 0xF8000004)]:
        pack_into("<I", window, off, word)
    window[0x1E54:0x1E56] = b"\0\0"  # Compensate for the two FF bytes of the reset target.
    window[0x2AB8:0x2AC4] = b"AUTOEXEC.BIN"
    window[0x4614:0x461F] = b"EOS_DEVELOP"
    window[0x4620:0x4628] = b"BOOTDISK"
    return crc_fixture(window, "2920d434")


def crc_fixture(window, patch):
    # Fixed synthetic adjustments make checksum equality a real test precondition.
    window[0x1000:0x1004] = bytes.fromhex(patch)
    return window


class BootromVerifyTest(unittest.TestCase):
    def check_layout(self, size, expected_offsets):
        window = sample()
        with TemporaryFile() as capture:
            capture.truncate(size)
            for offset in expected_offsets:
                capture.seek(offset)
                capture.write(window)
            self.assertEqual(identify(capture), (expected_offsets, hashlib.sha256(window).hexdigest()))

    def test_bare_window(self):
        self.check_layout(0x10000, [0])

    def test_full_flash(self):
        self.check_layout(0x800000, [0x7F0000])

    def test_rom1(self):
        for offsets in ([0x7F0000], [0xFF0000], [0x7F0000, 0xFF0000]):
            with self.subTest(offsets=offsets):
                self.check_layout(0x1000000, offsets)

    def test_rejects_truncated_and_erased_windows(self):
        with TemporaryFile() as capture:
            capture.write(sample()[:-1])
            with self.assertRaisesRegex(ValueError, "unsupported size"):
                identify(capture)
            capture.seek(0)
            capture.write(b"\xff" * 0x10000)
            with self.assertRaisesRegex(ValueError, "no window matches"):
                identify(capture)

    def test_rejects_one_changed_byte_by_crc(self):
        window = sample()
        window[0x100] = 1
        self.assertIn("CRC-32", mismatch(window))

    def test_checks_independent_landmarks_even_when_crc_matches(self):
        for offset, byte, patch, reason in (
            (0x100, 0xFF, "d052ae95", "counts per sector"),
            (0x235, 0xFE, "9d83b645", "word differs"),
            (0x2AB8, ord("B"), "c6d2131b", "string differs"),
        ):
            with self.subTest(offset=offset):
                window = sample()
                window[offset] = byte
                crc_fixture(window, patch)
                self.assertEqual(zlib.crc32(window), 0xF2139226)
                self.assertIn(reason, mismatch(window))

    def test_rejects_nonidentical_mirrors_with_matching_individual_fingerprints(self):
        first, second = sample(), sample()
        second[0x100] = 1
        crc_fixture(second, "65c866dd")
        self.assertIsNone(mismatch(first))
        self.assertIsNone(mismatch(second))
        with TemporaryFile() as capture:
            capture.seek(0x7F0000)
            capture.write(first)
            capture.seek(0xFF0000)
            capture.write(second)
            with self.assertRaisesRegex(ValueError, "differ byte-for-byte"):
                identify(capture)


if __name__ == "__main__":
    unittest.main()
