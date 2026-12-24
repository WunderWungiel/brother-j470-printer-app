# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/hbpdump.py against Brother filter captures.

Captures live in fixtures/private/hbp (gitignored, produced by
tools/rig/print/capture-matrix.sh). Tests that need them are skipped when
they are absent. Synthetic-row tests always run.
"""
import concurrent.futures
import json
import os
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hbpdump  # noqa: E402

CAPS = os.path.join(ROOT, "fixtures", "private", "hbp")
MANIFEST = os.path.join(CAPS, "manifest.json")
HAVE_CAPS = os.path.exists(MANIFEST)


def load(case):
    with open(os.path.join(CAPS, case + ".hbp"), "rb") as f:
        return f.read()


class TestRowCodec(unittest.TestCase):
    def test_unpack_zero_run_then_literals(self):
        # 0x43 = 2 literals after 3 zeros
        self.assertEqual(hbpdump.unpack_row(bytes([0x43, 0x11, 0x22])), b"\0\0\0\x11\x22")

    def test_unpack_pure_zero_run(self):
        self.assertEqual(hbpdump.unpack_row(bytes([0x1F, 0x01])), bytes(32))

    def test_unpack_overrun_rejected(self):
        with self.assertRaises(hbpdump.HbpError):
            hbpdump.unpack_row(bytes([0x60, 0x11]))

    # Row forms Brother never sends (hbp.md §4.3); --strict rejects them.
    def test_row_form_brother(self):
        self.assertIsNone(hbpdump.row_form_error(bytes([0x21, 0x11, 0x1F, 0x1F, 0x03])))

    def test_row_form_zero_control(self):
        self.assertIn("0x00", hbpdump.row_form_error(bytes([0x00, 0x21, 0x11])))

    def test_row_form_31_with_literals(self):
        self.assertIn("31", hbpdump.row_form_error(bytes([0x3F, 0x11])))

    def test_row_form_zero_literal(self):
        self.assertIn("zero literal", hbpdump.row_form_error(bytes([0x40, 0x11, 0x00])))

    def test_strict_rejects_short_row(self):
        # Two rows on one page that decode to different widths.
        page = {"passes": [{"rows": [(0, bytes([0x1F, 0x01])), (1, bytes([0x1F]))]}]}
        self.assertIn("width", hbpdump.strict_row_errors([page])[0])


def dump_strict(case):
    return subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "hbpdump.py"),
                           os.path.join(CAPS, case + ".hbp"), "--strict", "--summary"],
                          capture_output=True, text=True)


def row_errors(case):
    _, pages = hbpdump.parse(load(case), keep_rows=True)
    return hbpdump.strict_row_errors(pages)


@unittest.skipUnless(HAVE_CAPS, "fixtures/private/hbp absent (run tools/rig/print/capture-matrix.sh)")
class TestCaptures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(MANIFEST) as f:
            cls.manifest = json.load(f)

    def test_strict_all_captures(self):
        names = [c["case"] for c in self.manifest]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
            for name, r in zip(names, ex.map(dump_strict, names)):
                with self.subTest(case=name):
                    self.assertEqual(r.returncode, 0, r.stderr)

    def test_strict_rows_all_captures(self):
        names = [c["case"] for c in self.manifest]
        with concurrent.futures.ProcessPoolExecutor() as ex:
            for name, errors in zip(names, ex.map(row_errors, names)):
                with self.subTest(case=name):
                    self.assertEqual(errors, [])

    def test_resolution_field(self):
        # The stream has no resolution field; resolution is implied by the
        # mode (I byte / R / pass geometry). No product setting yields 300 dpi
        # horizontally (see hbp.md "Resolution"), so the queue's 300/600 dpi pair
        # is checked as plain (600x300) vs high-quality media (1200x2400).
        for case, want in (("base", (600, 300)), ("md-glossy-photo", (1200, 2400)),
                           ("md-inkjet-photo", (1200, 2400)), ("k100-mono", (600, 300))):
            with self.subTest(case=case):
                _, pages = hbpdump.parse(load(case), keep_rows=True)
                self.assertEqual(hbpdump.page_resolution(pages[0]), want)

    def test_hq_pixel_format(self):
        # HQ rows pack four 2-bit pixels per byte (levels 0..3) at 1200 dpi.
        pg = hbpdump.decode_planes(load("md-glossy-photo"))[0]
        self.assertEqual(pg["bpp"], 2)
        multi = False
        for rows in pg["planes"].values():
            for r in rows:
                for b in r:
                    if sum(1 for k in range(4) if (b >> (2 * k)) & 3) >= 2:
                        multi = True
        self.assertTrue(multi, "no byte with two non-zero 2-bit fields")
        _, pages = hbpdump.parse(load("md-glossy-photo"), keep_rows=True)
        self.assertEqual(hbpdump.page_resolution(pages[0]), (1200, 2400))

    def test_plain_levels(self):
        pg = hbpdump.decode_planes(load("base"))[0]
        self.assertEqual(pg["bpp"], 4)
        seen = set()
        for rows in pg["planes"].values():
            for r in rows:
                seen.update(r)
        nibbles = {b >> 4 for b in seen} | {b & 15 for b in seen}
        self.assertLessEqual(nibbles, set(range(5)))

    def test_feed_total_per_size(self):
        # The page-out target T_end is fixed per (size, border, mode). Plain
        # bordered pages whose last 209-row band already reaches T_end end
        # with no page-out feed, so their total is the last pass position.
        groups = {}
        for c in self.manifest:
            if c["page"] == "duplex-4p" or c["case"] == "q-plainfast":
                continue
            _, pages = hbpdump.parse(load(c["case"]))
            pg = pages[0]
            h = pg["header"]
            key = (h["size_code"], hbpdump.border_class(h), pg["I"] == 0x31)
            groups.setdefault(key, []).append((c["case"], pg))
        for key, caps in groups.items():
            t_end = max(pg["feed_total"] for _, pg in caps)
            for case, pg in caps:
                with self.subTest(case=case):
                    if pg["feed_total"] == t_end:
                        continue
                    self.assertEqual(key[1:], ("bordered", False), "only plain bordered may stop short")
                    last = sum(ps["feed_before"] for ps in pg["passes"])
                    self.assertEqual(pg["feed_total"], last, "no page-out feed")
                    self.assertGreater(last + 209 * 80, t_end, "last band reaches T_end")
        tot = {k: max(pg["feed_total"] for _, pg in v) for k, v in groups.items()}
        self.assertEqual(tot[(1, "bordered", False)], 291440)
        self.assertEqual(tot[(1, "borderless", False)], 289920)
        self.assertEqual(tot[(10, "envelope", False)], 166720)

    def test_imageable_width_every_size(self):
        # Every size code captured has a measured imageable width, so
        # page_resolution resolves x for every capture with ink. PlainFast
        # (q-plainfast) is a 150-dpi mode we never emit (hbp.md 4.3).
        for c in self.manifest:
            if c["case"] == "q-plainfast":
                continue
            with self.subTest(case=c["case"]):
                _, pages = hbpdump.parse(load(c["case"]), keep_rows=True)
                r = hbpdump.page_resolution(pages[0])
                if r is not None:
                    self.assertIn(r[0], (600, 1200))

    def test_page_count(self):
        for case in ("duplex-none", "duplex-long", "duplex-short"):
            with self.subTest(case=case):
                _, pages = hbpdump.parse(load(case))
                self.assertEqual(len(pages), 4)

    def test_decompress_white(self):
        pages = hbpdump.decode_planes(load("white"))
        self.assertEqual(len(pages), 1)
        for plane, rows in pages[0]["planes"].items():
            self.assertFalse(any(any(r) for r in rows), plane)

    def test_decompress_k100(self):
        pg = hbpdump.decode_planes(load("k100"))[0]
        self.assertEqual(pg["mode"], "color")
        for plane in ("C", "M", "Y"):
            self.assertFalse(any(any(r) for r in pg["planes"][plane]), plane)
        self.assertGreater(sum(1 for r in pg["planes"]["K"] if any(r)), 3000)

    def test_duplex_long_front_is_rotated(self):
        # Long-edge duplex: fronts (2R=1) carry swapped vertical margins.
        _, pages = hbpdump.parse(load("duplex-long"))
        front, back = pages[0]["header"], pages[1]["header"]
        self.assertEqual((front["duplex_side"], back["duplex_side"]), (1, 2))
        self.assertEqual(front["margins"][:2], back["margins"][1::-1])


if __name__ == "__main__":
    unittest.main(verbosity=2)
