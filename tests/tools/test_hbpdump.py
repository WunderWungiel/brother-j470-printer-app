"""Tests for tools/hbpdump.py against Brother filter captures.

Captures live in fixtures/private/hbp (gitignored, produced by
tools/rig/print/capture-matrix.sh). Tests that need them are skipped when
they are absent. Synthetic-row tests always run.
"""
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


@unittest.skipUnless(HAVE_CAPS, "fixtures/private/hbp absent (run tools/rig/print/capture-matrix.sh)")
class TestCaptures(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        with open(MANIFEST) as f:
            cls.manifest = json.load(f)

    def test_strict_all_captures(self):
        for c in self.manifest:
            with self.subTest(case=c["case"]):
                r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "hbpdump.py"),
                                    os.path.join(CAPS, c["case"] + ".hbp"), "--strict", "--summary"],
                                   capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)

    def test_resolution_field(self):
        # The stream has no resolution field; resolution is implied by the
        # mode (I byte / R / pass geometry). No product setting yields 300 dpi
        # horizontally (see hbp.md "Resolution"), so the plan's 300/600 pair
        # is checked as plain (600x300) vs high-quality media (600x2400).
        for case, want in (("base", (600, 300)), ("md-glossy-photo", (600, 2400)),
                           ("md-inkjet-photo", (600, 2400)), ("k100-mono", (600, 300))):
            with self.subTest(case=case):
                _, pages = hbpdump.parse(load(case), keep_rows=True)
                self.assertEqual(hbpdump.page_resolution(pages[0]), want)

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
    unittest.main()
