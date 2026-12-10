#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Coordinate and sampling math for the offline calibration measurements."""
import os
import sys
import tempfile
from unittest.mock import patch
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "rig", "print"))
import measure  # noqa: E402


class MappingTest(unittest.TestCase):
    def test_a4_raster_origin_is_at_the_documented_offset(self):
        spec = measure.A4_BORDERED
        # L=75 px at 600 dpi is the left edge of raster pixel 0.
        self.assertEqual(measure.x_pixel(75 * 72 / 600, spec), 0)
        # Raster row 0 sits T=74 px below the page's top edge.
        page_h = 842.0
        self.assertEqual(measure.feed_at(page_h - 74 * 72 / 600, page_h, spec),
                         spec["Y0"])

    def test_nine_point_top_margin_is_half_a_600dpi_pixel_below_row_zero(self):
        spec = measure.A4_BORDERED
        feed = measure.feed_at(842 - 9, 842, spec)
        self.assertEqual(feed, spec["Y0"] + 40)

    def test_nibble_order_is_high_first(self):
        row = bytes([0x12, 0x34])
        self.assertEqual([measure.nibble(row, i) for i in range(4)],
                         [1, 2, 3, 4])

    def test_rejects_non_a4_patch_coordinates_for_a4_capture(self):
        page = {"mode": "color", "I": 0x41, "header": {"size_code": 1}}
        with tempfile.TemporaryFile() as capture:
            with patch("builtins.open", return_value=capture), \
                    patch.object(measure.hbpdump, "parse", return_value=({}, [page])), \
                    patch.object(measure.hbpdump, "border_class", return_value="bordered"), \
                    patch.object(measure, "sample", return_value=dict.fromkeys("CMYK", 0.0)):
                with self.assertRaisesRegex(SystemExit, "only A4"):
                    measure.measure("capture.hbp", size="Letter")

    def test_rejects_invalid_patch_inset(self):
        for inset in (-0.1, 0.5, float("nan")):
            with self.subTest(inset=inset):
                with self.assertRaisesRegex(SystemExit, "inset"):
                    measure.measure("unused.hbp", inset=inset)


class CaptureTest(unittest.TestCase):
    def assert_rejected(self, commands, reason):
        page = {"mode": "color", "I": 0x41,
                "header": {"size_code": 1, "margins": [63, 74, 70, 11],
                           "P": [128, 1, 209]},
                "passes": []}
        with tempfile.TemporaryFile() as capture:
            with patch("builtins.open", return_value=capture), \
                    patch.object(measure.hbpdump, "parse", return_value=(commands, [page])):
                with self.assertRaisesRegex(SystemExit, reason):
                    measure.measure("capture.hbp")

    def test_rejects_page_without_form_feed(self):
        self.assert_rejected([measure.hbpdump.Cmd(0, "R")], "incomplete page")

    def test_rejects_completed_page_with_missing_patch_samples(self):
        self.assert_rejected([measure.hbpdump.Cmd(0, "R"),
                              measure.hbpdump.Cmd(1, "FF")], "no valid samples")


class SampleTest(unittest.TestCase):
    def _page(self, rows):
        return {"passes": [{"feed_before": measure.A4_BORDERED["Y0"],
                            "slots": 8, "rows": rows}]}

    def test_blank_nozzle_rows_count_as_no_ink(self):
        # Row 0 carries C=4 across the sampled width; row 1 is blank.
        page = self._page([(0, bytes([0x40, 0x44, 0x44]))])
        means = measure.sample(page, 0, 4, 16720, 16800)
        # Four pixels at level 4 over two rows of four pixels: 16/(8*4).
        # Skipping the blank row would give 1.0 instead of 0.5.
        self.assertAlmostEqual(means["C"], 0.5)
        self.assertEqual(means["M"], 0.0)
        self.assertEqual(means["Y"], 0.0)
        self.assertEqual(means["K"], 0.0)

    def test_samples_only_rows_and_pixels_inside_the_box(self):
        page = self._page([(0, bytes([0x40, 0x44, 0x44])),
                           (4, bytes([0x40, 0x11, 0x11]))])
        means = measure.sample(page, 0, 2, 16800, 16800)
        self.assertAlmostEqual(means["C"], 1 / 4)

    def test_rejects_short_decoded_rows(self):
        page = self._page([(0, bytes([0x21, 0x44]))])
        with self.assertRaisesRegex(measure.hbpdump.HbpError, "expected 8"):
            measure.sample(page, 0, 4, 16720, 16720, expected_width=8)


if __name__ == "__main__":
    unittest.main(verbosity=2)
