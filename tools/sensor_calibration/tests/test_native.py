"""Tests for CR2 slice reconstruction and the decoder contract."""

from __future__ import annotations

import unittest

import numpy as np

from tools.sensor_calibration.native import DecodeError, reconstruct_slices


class SliceReconstructionTests(unittest.TestCase):
    def test_reconstructs_slice_major_stream(self) -> None:
        flat = np.arange(10, dtype=np.uint16)
        stream = flat.reshape(2, 5)  # one LJ92 row-pair, not the sensor frame
        out = reconstruct_slices(stream, [1, 3, 2], expected_height=2, expected_width=5)
        expected = np.array([[0, 1, 2, 6, 7], [3, 4, 5, 8, 9]], dtype=np.uint16)
        self.assertTrue((out == expected).all())

        # Control: the un-reconstructed stream is a different image.
        self.assertFalse((stream == expected).all())

    def test_rejects_truncated_stream(self) -> None:
        stream = np.zeros((2, 4), dtype=np.uint16)
        with self.assertRaises(DecodeError):
            reconstruct_slices(stream, [1, 3, 2], expected_height=2, expected_width=5)

    def test_zero_slice_count_is_a_no_op(self) -> None:
        stream = np.arange(12, dtype=np.uint16).reshape(3, 4)
        out = reconstruct_slices(stream, [0, 0, 0])
        self.assertTrue((out == stream).all())


if __name__ == "__main__":
    unittest.main()
