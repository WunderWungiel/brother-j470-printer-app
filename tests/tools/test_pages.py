#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Structure checks for the synthetic PostScript pages used by the capture rig."""
import os
import re
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "rig", "print"))
import pages  # noqa: E402

W, H = pages.SIZES_PT["A4"]
RECT = re.compile(
    r"([0-9.]+) ([0-9.]+) ([0-9.]+) setrgbcolor\s+"
    r"([0-9.]+) ([0-9.]+) ([0-9.]+) ([0-9.]+) rectfill")


class CalibrationPatchesTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.body = "\n".join(pages.PAGES["calibration-patches"](W, H))
        cls.fills = [(tuple(float(v) for v in m.group(1, 2, 3)),
                      tuple(float(v) for v in m.group(4, 5, 6, 7)))
                     for m in RECT.finditer(cls.body)]
        cls.labels = set(re.findall(r"#([0-9A-F]{6})", cls.body))

    def test_draws_a_patch_for_every_label(self):
        self.assertGreaterEqual(len(self.fills), 80)
        self.assertEqual(len(self.labels), len(self.fills))
        drawn = {"%02X%02X%02X" % tuple(round(v * 255) for v in rgb)
                 for rgb, _ in self.fills}
        self.assertEqual(drawn, self.labels)

    def test_neutral_steps_run_from_black_to_white(self):
        neutrals = {round(rgb[0], 3) for rgb, _ in self.fills
                    if abs(rgb[0] - rgb[1]) < 1e-6 and abs(rgb[1] - rgb[2]) < 1e-6}
        self.assertEqual(neutrals, {round(i / 10, 3) for i in range(11)})

    def test_includes_primary_and_secondary_hues(self):
        drawn = {tuple(round(v, 3) for v in rgb) for rgb, _ in self.fills}
        for rgb in [(1, 0, 0), (1, 1, 0), (0, 1, 0),
                    (0, 1, 1), (0, 0, 1), (1, 0, 1)]:
            self.assertIn(tuple(float(v) for v in rgb), drawn)

    def test_patches_stay_on_the_page_and_do_not_overlap(self):
        for _, (x, y, w, h) in self.fills:
            self.assertGreaterEqual(x, 0)
            self.assertGreaterEqual(y, 0)
            self.assertLessEqual(x + w, W)
            self.assertLessEqual(y + h, H)
        for i, (_, a) in enumerate(self.fills):
            for _, b in self.fills[i + 1:]:
                overlap = (min(a[0] + a[2], b[0] + b[2]) - max(a[0], b[0]))
                vertical = (min(a[1] + a[3], b[1] + b[3]) - max(a[1], b[1]))
                self.assertFalse(overlap > 0.01 and vertical > 0.01,
                                 f"patches overlap: {a} {b}")


class CalibrationDarkTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.body = "\n".join(pages.PAGES["calibration-dark"](W, H))
        cls.fills = [(tuple(float(v) for v in m.group(1, 2, 3)),
                      tuple(float(v) for v in m.group(4, 5, 6, 7)))
                     for m in RECT.finditer(cls.body)]

    def test_draws_dark_hue_and_saturation_sweep(self):
        self.assertEqual(len(self.fills), 72)
        for rgb, _ in self.fills:
            self.assertLessEqual(max(rgb), 0.201)
        drawn = {tuple(round(v, 3) for v in rgb) for rgb, _ in self.fills}
        # At value 0.1 and full saturation each hue keeps two channels at 0.
        self.assertIn((0.1, 0.0, 0.0), drawn)
        self.assertIn((0.0, 0.1, 0.0), drawn)
        self.assertIn((0.0, 0.0, 0.1), drawn)

    def test_labels_match_the_drawn_colours(self):
        labels = set(re.findall(r"#([0-9A-F]{6})", self.body))
        drawn = {"%02X%02X%02X" % tuple(round(v * 255) for v in rgb)
                 for rgb, _ in self.fills}
        self.assertEqual(labels, drawn)


class CalibrationPrecompTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.base = pages.calibration_layout(W, H)
        cls.body = "\n".join(pages.PAGES["calibration-precomp"](W, H))
        cls.fills = [(tuple(float(v) for v in m.group(1, 2, 3)),
                      tuple(float(v) for v in m.group(4, 5, 6, 7)))
                     for m in RECT.finditer(cls.body)]

    def test_same_layout_and_labels_but_boosted_colours(self):
        self.assertEqual(len(self.fills), len(self.base))
        self.assertEqual(set(re.findall(r"#([0-9A-F]{6})", self.body)),
                         {p["label"].split("#")[1] for p in self.base})
        drawn = {tuple(round(v, 2) for v in rgb) for rgb, _ in self.fills}
        original = {tuple(round(v, 2) for v in p["rgb"]) for p in self.base}
        self.assertNotEqual(drawn, original)

    def test_mid_grey_is_unchanged_and_contrast_expands_around_it(self):
        by_hex = {p["label"].split("#")[1]: p["rgb"] for p in self.base}
        fills = {tuple(round(v * 255) for v in rgb) for rgb, _ in self.fills}
        self.assertIn((128, 128, 128), fills)      # mid grey stays put
        self.assertIn((0, 0, 0), fills)            # black stays black
        self.assertIn((255, 255, 255), fills)      # white stays white
        self.assertNotIn(tuple(round(v * 255) for v in by_hex["4C4C4C"]), fills)


if __name__ == "__main__":
    unittest.main(verbosity=2)
