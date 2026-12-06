#!/usr/bin/env python3
"""Coordinate and sampling math for the offline calibration measurements."""
import os
import sys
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


if __name__ == "__main__":
    unittest.main()
