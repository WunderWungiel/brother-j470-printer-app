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


def stream(mode=0x41, extra=b"", size=b"s\x01", body=b"", family=1, tail=b"\x1b@"):
    """A one-page job in the form the Windows driver sends."""
    esc = bytes([0x1B, 0x7C, family, 0, 0x0C])
    head = (b"R\x02\x01I" + bytes([mode]) + b"M\x08D\0N\x04\0N\x05\0P\x80\x01\xd1T\x01" + size +
            b"S" + bytes([68, 0, 68, 0, 68, 0, 72, 0]) + b"y\0US\x04\0\x02\x01\0\x51Y\0\0X\0\0")
    return bytes(4608) + esc + b"\x1b@" + esc + extra + head + body + tail


class TestWindowsStreams(unittest.TestCase):
    PASS = b"F\x50\x41ivT\x32\x01"

    def parse(self, data):
        return hbpdump.parse(data, keep_rows=True)[1]

    def test_login_name_and_short_padding(self):
        page, = self.parse(stream(extra=b"4Yuser\0", body=b"I\x41F\x01\0\x0c"))
        self.assertEqual(page["header"]["user"], "user")
        self.assertEqual(page["padding"], 2)
        self.assertEqual(page["header"]["margins"], [68, 68, 68, 72])

    def test_custom_size_width_is_not_a_command(self):
        for width in (b"\x62\x01", b"\x53\x01"):        # 0x53 is also S
            page, = self.parse(stream(size=b"s\xff" + width, body=b"I\x41F\x01\0\x0c"))
            self.assertEqual(page["header"]["custom_width"], int.from_bytes(width, "little"))
            self.assertEqual(page["header"]["margins"], [68, 68, 68, 72])

    def test_band_markers_inside_the_body(self):
        body = b"I\x40" + self.PASS + b"\x5a" * 2 + b"I\x40\x5a" + b"I\x40F\x01\0\x0c"
        page, = self.parse(stream(mode=0x40, body=body))
        self.assertEqual(page["bands"], 3)
        self.assertEqual(page["passes"][0]["slots"], 3)
        self.assertEqual(page["feed_total"], 0x4151)

    def test_page_mark_before_the_form_feed(self):
        page, = self.parse(stream(body=b"I\x41F\x01\0t\x0c"))
        self.assertTrue(page["more_pages"])

    def test_last_copy_ends_without_a_form_feed(self):
        page, = self.parse(stream(body=b"I\x41F\x01\0"))
        self.assertFalse(page["more_pages"])

    def test_two_bit_modes(self):
        for mode, bits in ((0x30, 2), (0x31, 2), (0x40, 4), (0x41, 4)):
            page, = self.parse(stream(mode=mode, body=bytes([0x49, mode]) + b"\x0c"))
            self.assertEqual(hbpdump.bits_per_pixel(page), bits)

    def test_truncated_fields(self):
        for data in (stream(extra=b"4Yuser", body=b"")[:4630], stream(size=b"s\xff\x62")[:4660],
                     stream(body=b"I\x41F\x01", tail=b""), stream(body=b"I\x41F\x01\0", tail=b"")):
            with self.assertRaises(hbpdump.HbpError):
                self.parse(data)

    def jpeg(self, blocks, tail=b"G\0\0\xff\x1b@"):
        body = b"".join(b"G" + len(b).to_bytes(2, "little") + b"\0" + b for b in blocks)
        head = (b"4Yuser\0R\x03\x03q\x02\x02p\xd4\x12\xdc\x1aI\x31D\xffN\x04\0N\x05\0T\x01s\x01S" +
                bytes([68, 0, 68, 0, 68, 0, 72, 0]) + b"h\x02y\0Y\0\0X\0\0")
        esc = b"\x1b|\x02\0\x0c"
        return bytes(4608) + esc + b"\x1b@" + esc + head + body + tail

    def test_jpeg_family(self):
        page, = self.parse(self.jpeg([b"\xff\xd8ab", b"c\xff\xd9"]))
        self.assertEqual(page["family"], "jpeg")
        self.assertEqual(page["header"]["jpeg_size"], [4820, 6876])
        self.assertEqual(page["jpeg"], b"\xff\xd8abc\xff\xd9")

    def test_jpeg_family_truncated(self):
        good = self.jpeg([b"\xff\xd8ab"])
        for data in (good[:-6], good[:-9], self.jpeg([b"\xff\xd8ab"], b"G\x05\0\0ab")):
            with self.assertRaises(hbpdump.HbpError):
                self.parse(data)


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
