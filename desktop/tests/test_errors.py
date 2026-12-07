from __future__ import annotations

import unittest

from desktop.darkroom.errors import explain


class ErrorHintMatchingTests(unittest.TestCase):
    def test_substrings_inside_other_words_do_not_match(self):
        # "lock" in "block", "lut" in "absolute" and "raw" in "withdraw" used to
        # pick a rule; now they fall through to the unclassified first line.
        self.assertEqual(explain("block size is invalid").summary, "block size is invalid")
        self.assertEqual(explain("absolute path is wrong").summary, "absolute path is wrong")
        self.assertEqual(explain("withdraw the request").summary, "withdraw the request")

    def test_whole_words_still_classify(self):
        self.assertIn("LUT", explain("cannot load the LUT (.cube or .sl3d)").summary)
        self.assertIn("RAW", explain("16-bit RAW development failed").summary)
        self.assertIn("work folder", explain("work directory is busy").summary)
        self.assertIn("checksum", explain("SLN entry failed its checksum").summary)


if __name__ == "__main__":
    unittest.main()
