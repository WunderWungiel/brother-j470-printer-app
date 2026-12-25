#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""The scan-back calibration tools: ink chart and patch reader."""
import os
import sys
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "..", "tools", "rig", "print"))
import inkchart  # noqa: E402
import pages  # noqa: E402

try:
    import numpy as np
    from PIL import Image, ImageDraw
    import fit_scan
    import scanread
except ImportError as error:
    scanread, MISSING = None, str(error)
else:
    MISSING = ""

W, H = pages.SIZES_PT["A4"]


class CommittedTable(unittest.TestCase):
    def test_header_matches_the_fit(self):
        header = os.path.join(inkchart.gen.ROOT, "libbrj", "color_calibration.h")
        with open(header) as f:
            self.assertEqual(f.read(), inkchart.gen.render(*inkchart.gen.load()))

    @unittest.skipUnless(scanread, f"fit_scan needs numpy: {MISSING}")
    def test_fit_meets_the_colour_targets(self):
        model, target = fit_scan.load()
        table = inkchart.gen.load()
        patches = pages.calibration_layout(W, H) + pages.calibration_dark_layout(W, H)
        ink = np.array([inkchart.ink_for(inkchart.rgb8(p["rgb"]), *table) for p in patches])
        lab = scanread.to_lab(model.linear(ink))
        de = scanread.delta_e(lab, target)
        self.assertLess(de.mean(), 1.0)
        self.assertLess(np.percentile(de, 95), 3.0)
        chroma = [np.hypot(v[:119, 1], v[:119, 2]).mean() for v in (lab, target)]
        self.assertAlmostEqual(chroma[0] / chroma[1], 1.0, delta=0.03)


class InkChart(unittest.TestCase):
    def test_one_mixture_per_patch(self):
        self.assertEqual(len(inkchart.mixtures()), len(pages.ink_layout(W, H)))

    def test_text_is_black_and_the_background_is_bare(self):
        mix = inkchart.mixtures()
        self.assertEqual(mix[0], [0.0, 0.0, 0.0, 1.0])
        self.assertEqual(mix[10], [0.0] * 4)
        self.assertEqual(pages.ink_layout(W, H)[10]["rgb"], (1.0,) * 3)

    def test_patches_get_their_ink_within_limits(self):
        mix = inkchart.mixtures()
        n, c = inkchart.tables(mix)
        for p, want in zip(pages.ink_layout(W, H), mix):
            got = inkchart.ink_for(inkchart.rgb8(p["rgb"]), n, c)
            self.assertLessEqual(sum(a * b for a, b in zip(want, inkchart.LIMITS)),
                                 inkchart.TOTAL)
            for g, v, limit in zip(got, want, inkchart.LIMITS):
                self.assertAlmostEqual(g, v * limit, delta=0.03)

    def test_weights_sum_to_one(self):
        for rgb in [(0, 0, 0), (255, 255, 255), (1, 0, 0), (12, 200, 90), (128, 127, 128)]:
            self.assertAlmostEqual(sum(inkchart.weights(rgb).values()), 1.0, places=6)


@unittest.skipUnless(scanread, f"scanread needs numpy and Pillow: {MISSING}")
class ScanRead(unittest.TestCase):
    PAPER = (244, 246, 240)

    def scan(self, angle=0.0, shift=(0, 0), noise=0.0):
        """A drawn sheet as the scanner might return it, and the true colours."""
        s, over = 300 / 72, 2
        k = s * over
        img = Image.new("RGB", (round(W * k), round(H * k)), self.PAPER)
        d = ImageDraw.Draw(img)

        def box(x, y, w, h, fill):
            d.rectangle([x * k, (H - y - h) * k, (x + w) * k - 1, (H - y) * k - 1], fill)
        corners, orient = pages.scan_marks(W, H)
        for x, y in corners + [orient]:
            r = pages.MARK_PT / 2
            box(x - r, y - r, 2 * r, 2 * r, (25, 25, 25))
        true = []
        for p in pages.calibration_layout(W, H):
            rgb = tuple(round(20 + c * (q - 20)) for c, q in zip(p["rgb"], self.PAPER))
            box(p["x"], p["y"], p["w"], p["h"], rgb)
            true.append(rgb)
        img = img.rotate(angle, resample=Image.BICUBIC, fillcolor=self.PAPER,
                         translate=tuple(v * over for v in shift))
        img = img.resize((round(W * s), round(H * s)), Image.BOX)
        if noise:
            a = np.asarray(img, float)
            a = a + np.random.default_rng(1).normal(0, noise, a.shape)
            img = Image.fromarray(np.clip(a + 0.5, 0, 255).astype(np.uint8))
        return img, np.array(true)

    def check(self, img, true, limit):
        got = scanread.read(img, "scan-patches", dpi=300)
        white = scanread.to_linear(np.array(self.PAPER) / 255)
        want = scanread.to_lab(scanread.to_linear(true / 255) / white)
        de = scanread.delta_e([p["lab"] for p in got["patches"]], want)
        self.assertLess(de.max(), limit)

    def test_straight(self):
        self.check(*self.scan(), 0.5)

    def test_skewed_shifted_and_noisy(self):
        self.check(*self.scan(angle=1.2, shift=(18, -14), noise=4), 1.0)

    def test_upside_down(self):
        self.check(*self.scan(angle=180.8, shift=(-10, 12), noise=2), 1.0)

    def test_blank_sheet_is_refused(self):
        with self.assertRaises(scanread.ScanError):
            scanread.read(Image.new("RGB", (2479, 3508), self.PAPER), "scan-patches", dpi=300)

    def test_ciede2000_reference_pairs(self):
        # Sharma, Wu and Dalal's published test data.
        for a, b, want in [((50, 2.6772, -79.7751), (50, 0, -82.7485), 2.0425),
                           ((50, 2.5, 0), (73, 25, -18), 27.1492),
                           ((60.2574, -34.0099, 36.2677), (60.4626, -34.1751, 39.4387), 1.2644)]:
            self.assertAlmostEqual(float(scanread.delta_e(a, b)), want, places=4)


if __name__ == "__main__":
    unittest.main(verbosity=2)
