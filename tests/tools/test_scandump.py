# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/scandump.py against brscan4 network-scan captures.

Captures live in fixtures/private/scan (gitignored, produced by
tools/rig/scan/capture-matrix.sh). Each case has <case>.pcap (the TCP 54921
dialogue) and <case>.pnm (what Brother's own backend produced). Tests skip
when the captures are absent.

JPEG pages are decoded with libjpeg's `djpeg` (a host tool, not a Python
dependency). The Colour comparison is a PSNR bound, because JPEG decoders
differ in rounding.
"""
import math
import os
import re
import shutil
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import scandump  # noqa: E402

CAPS = os.path.join(ROOT, "fixtures", "private", "scan")
HAVE_CAPS = os.path.isdir(CAPS)
CASE_RE = re.compile(r"^fb-(colour|grey|lineart)-(\d+)(-sub)?$")
MODE_CODE = {"colour": "CGRAY", "grey": "GRAY64", "lineart": "TEXT"}
# Requests the device does not serve at the asked dpi: case -> leased (x, y).
# brscan4 then widens the image itself (interpolating, not repeating pixels).
LEASE_DIFFERS = {"fb-grey-1200-sub": (600, 1200)}


def cap(case):
    return os.path.join(CAPS, case + ".pcap")


def have(*cases):
    return all(os.path.exists(cap(c)) for c in cases)


def widen(px, w, k):
    """Repeat every pixel of a w-wide grey image k times horizontally."""
    return bytes(b for i in range(0, len(px), w) for b in px[i:i + w] for _ in range(k))


def flatbed_cases():
    if not HAVE_CAPS:
        return []
    out = []
    for f in sorted(os.listdir(CAPS)):
        if f.endswith(".pcap"):
            m = CASE_RE.match(f[:-5])
            if m and os.path.getsize(os.path.join(CAPS, f[:-5] + ".pnm")) > 0:
                out.append((f[:-5], m.group(1), int(m.group(2)), bool(m.group(3))))
    return out


def read_pnm(data):
    """Return (kind, width, height, pixel bytes). kind is 'P4', 'P5' or 'P6'."""
    toks, p = [], 0
    while len(toks) < (3 if data[:2] == b"P4" else 4):
        while data[p:p + 1].isspace():
            p += 1
        if data[p:p + 1] == b"#":
            p = data.index(b"\n", p) + 1
            continue
        q = p
        while not data[q:q + 1].isspace():
            q += 1
        toks.append(data[p:q].decode())
        p = q
    p += 1  # single whitespace after header
    return toks[0], int(toks[1]), int(toks[2]), data[p:]


def psnr(a, b, stride):
    se, n = 0, 0
    for i in range(0, min(len(a), len(b)), stride):
        d = a[i] - b[i]
        se += d * d
        n += 1
    return float("inf") if se == 0 else 10 * math.log10(255 * 255 * n / se)


class TestPackBits(unittest.TestCase):
    def test_literal_run(self):
        self.assertEqual(scandump.unpackbits(bytes([0x02, 1, 2, 3])), bytes([1, 2, 3]))

    def test_repeat_run(self):
        # 0xe7 = -25 -> next byte 26 times (a white 208-px line-art row)
        self.assertEqual(scandump.unpackbits(bytes([0xE7, 0x00])), bytes(26))

    def test_noop_byte_skipped(self):
        self.assertEqual(scandump.unpackbits(bytes([0x80, 0x00, 7])), bytes([7]))

    def test_literal_overrun_rejected(self):
        with self.assertRaises(scandump.ScanError):
            scandump.unpackbits(bytes([0x05, 1, 2]))


class TestRequests(unittest.TestCase):
    def test_parse_x_request(self):
        r, = scandump.parse_requests(b"\x1bX\nR=300,300\nM=CGRAY\nA=0,0,2480,3484\n\x80")
        self.assertEqual((r.type, r.fields["R"], r.fields["A"]), ("X", "300,300", "0,0,2480,3484"))

    def test_parse_bare_argument(self):
        r, = scandump.parse_requests(b"\x1bD\nADF\n\x80")
        self.assertEqual((r.type, r.args), ("D", ["ADF"]))


@unittest.skipUnless(HAVE_CAPS, "fixtures/private/scan absent (run tools/rig/scan/capture-matrix.sh)")
class TestFlatbed(unittest.TestCase):
    def test_have_full_matrix(self):
        # 18 from the first capture matrix, 6 from the `res` set
        self.assertEqual(len(flatbed_cases()), 24)

    def test_reconstruct_matches_scanimage(self):
        for case, mode, dpi, sub in flatbed_cases():
            with self.subTest(case=case):
                s = scandump.decode(os.path.join(CAPS, case + ".pcap"))
                self.assertEqual(len(s.pages), 1)
                with open(os.path.join(CAPS, case + ".pnm"), "rb") as f:
                    rk, rw, rh, rpx = read_pnm(f.read())
                k, w, h, px = read_pnm(scandump.page_to_pnm(s.pages[0]))
                if case in LEASE_DIFFERS:
                    # brscan4 widened a half-width grey image
                    k2 = dpi // LEASE_DIFFERS[case][0]
                    self.assertEqual((k, w * k2, h), (rk, rw, rh))
                    self.assertGreaterEqual(psnr(widen(px, w, k2), rpx, 1), 30.0)
                    continue
                self.assertEqual((k, w, h), (rk, rw, rh))
                if mode == "colour":
                    if s.pages[0].encoding == "JPEG" and not shutil.which("djpeg"):
                        self.skipTest("djpeg not installed")
                    stride = max(1, len(rpx) // 2_000_000) | 1
                    self.assertGreaterEqual(psnr(px, rpx, stride), 40.0)
                else:
                    self.assertEqual(px, rpx)

    def test_params_parsed(self):
        for case, mode, dpi, sub in flatbed_cases():
            with self.subTest(case=case):
                s = scandump.decode(os.path.join(CAPS, case + ".pcap"))
                x = [r for r in s.requests if r.type == "X"]
                self.assertEqual(len(x), 1)
                f = x[0].fields
                xdpi, ydpi = LEASE_DIFFERS.get(case, (dpi, dpi))
                self.assertEqual(f["R"], f"{xdpi},{ydpi}")
                self.assertEqual(f["M"], MODE_CODE[mode])
                a = [int(v) for v in f["A"].split(",")]
                px = lambda mm: mm * ydpi / 25.4  # noqa: E731
                pxx = lambda mm: mm * xdpi / 25.4  # noqa: E731
                # brscan4 aligns x to 16 px and shifts the origin by ~2.4 mm (x)
                # and ~2.1 mm (y) into device coordinates (see scan.md).
                self.assertEqual((a[0] % 16, a[2] % 16), (0, 0), f"A={a}")
                if sub:
                    # asked: 50x50 mm box at 20,20 mm
                    self.assertLessEqual(abs((a[2] - a[0]) - pxx(50)), 16, f"A={a}")
                    self.assertLessEqual(abs((a[3] - a[1]) - px(50)), 2, f"A={a}")
                    self.assertLessEqual(abs(a[0] - pxx(20)), pxx(4), f"A={a}")
                    self.assertLessEqual(abs(a[1] - px(20)), px(3), f"A={a}")
                else:
                    self.assertEqual(a[:2], [0, 0])
                    self.assertGreater(a[2], 200 * dpi / 25.4)  # wider than 200 mm


RES_CASES = ["fb-colour-150-sub", "fb-colour-200-sub", "fb-colour-400-sub",
             "fb-colour-1200-sub", "fb-grey-1200-sub", "fb-lineart-1200-sub"]


@unittest.skipUnless(have(*RES_CASES), "res captures absent (capture-matrix.sh res)")
class TestResolutions(unittest.TestCase):
    def test_resolution_leases(self):
        for case in RES_CASES:
            with self.subTest(case=case):
                dpi = int(case.split("-")[2])
                s = scandump.decode(cap(case))
                x, = [r for r in s.requests if r.type == "X"]
                want = LEASE_DIFFERS.get(case, (dpi, dpi))
                self.assertEqual((s.lease["xdpi"], s.lease["ydpi"]), want)
                self.assertEqual(x.fields["R"], "%d,%d" % want)
                a = [int(v) for v in x.fields["A"].split(",")]
                pg, = s.pages
                if pg.encoding == "JPEG" and not shutil.which("djpeg"):
                    self.skipTest("djpeg not installed")
                _, w, h, _ = read_pnm(scandump.page_to_pnm(pg))
                self.assertEqual((w, h), (a[2] - a[0], a[3] - a[1]))


@unittest.skipUnless(have("adf-grey-300", "adf-lineart-300"),
                     "ADF RLENGTH captures absent (capture-matrix.sh adf-rle)")
class TestAdfRlength(unittest.TestCase):
    def test_adf_rlength_pages(self):
        for case in ("adf-grey-300", "adf-lineart-300"):
            with self.subTest(case=case):
                s = scandump.decode(cap(case))
                self.assertEqual([p.number for p in s.pages], [1, 2])
                x, = [r for r in s.requests if r.type == "X"]
                a = [int(v) for v in x.fields["A"].split(",")]
                for pg in s.pages:
                    # rows stop at the paper's end (~297 mm), short of the asked height
                    self.assertLess(len(pg.rows), a[3] - a[1])
                    self.assertGreater(len(pg.rows), 290 * 300 / 25.4)
                    self.assertEqual(int.from_bytes(pg.end_header[3:5], "little"), pg.number)
                    with open(os.path.join(CAPS, f"{case}-p{pg.number}.pnm"), "rb") as f:
                        ref = read_pnm(f.read())
                    self.assertEqual(read_pnm(scandump.page_to_pnm(pg)), ref)

    def test_rlength_payload_counted(self):
        s = scandump.decode(cap("adf-grey-300"))
        for pg in s.pages:
            self.assertEqual(pg.payload_bytes, sum(c[6] for c in pg.chunks))
            self.assertGreater(pg.payload_bytes, 0)


@unittest.skipUnless(have("fb-adf-loaded"), "fb-adf-loaded capture absent")
class TestFlatbedFeederLoaded(unittest.TestCase):
    def test_device_switches_to_feeder(self):
        s = scandump.decode(cap("fb-adf-loaded"))
        self.assertEqual(s.lease["adf"], 1)
        d, = [r for r in s.requests if r.type == "D"]
        self.assertEqual(d.args, ["ADF"])
        self.assertIn(("s", "reply 80"), s.connections[-1])
        self.assertEqual(len(s.pages), 1)


@unittest.skipUnless(have("fb-errdif-300-sub"), "errdif capture absent")
class TestErrdif(unittest.TestCase):
    def test_errdif_is_1bit_rlength(self):
        s = scandump.decode(cap("fb-errdif-300-sub"))
        x, = [r for r in s.requests if r.type == "X"]
        self.assertEqual((x.fields["M"], x.fields["C"]), ("ERRDIF", "RLENGTH"))
        self.assertNotIn("J", x.fields)
        pg, = s.pages
        self.assertEqual({len(r) for r in pg.rows}, {(pg.width + 7) // 8})


@unittest.skipUnless(have("cancel-fb-600", "after-cancel"), "cancel captures absent")
class TestCancel(unittest.TestCase):
    def test_cancel_dialogue(self):
        s = scandump.decode(cap("cancel-fb-600"))
        self.assertEqual(s.after_x, b"\x1bR")   # ESC R, no LF, no 0x80
        self.assertIn(("s", "reply 83"), s.connections[-1])

    def test_chunk_in_flight_stays_on_its_page(self):
        # the device finishes the chunk in flight after ESC R: same page, no page end
        s = scandump.decode(cap("cancel-fb-600"))
        pg, = s.pages
        self.assertIsNone(pg.end_header)

    def test_scan_right_after_cancel(self):
        s = scandump.decode(cap("after-cancel"))
        self.assertEqual(s.status, ["+OK 200", "+OK 200"])
        self.assertEqual(len(s.pages), 1)


@unittest.skipUnless(have("busy-b"), "busy captures absent (capture-matrix.sh busy)")
class TestBusy(unittest.TestCase):
    def test_busy_greeting(self):
        # The device serves one connection at a time and never queues:
        # a second client is greeted -NG 401 and brscan4 gives up.
        s = scandump.decode(cap("busy-b"))
        self.assertIn(b"-NG 401\r\n", s.greetings)
        self.assertIn(b"+OK 200\r\n", s.greetings)   # busy-a's own connections


@unittest.skipUnless(os.path.exists(os.path.join(CAPS, "adf-colour-300.pcap")),
                     "ADF capture absent (capture-matrix.sh adf)")
class TestAdf(unittest.TestCase):
    def test_adf_pages(self):
        s = scandump.decode(os.path.join(CAPS, "adf-colour-300.pcap"))
        self.assertEqual(len(s.pages), 3)

    def test_adf_pages_match_scanimage(self):
        # ADF pages are truncated JPEGs (SOF claims the requested legal height);
        # brscan4 fills below the paper with white, and so must we.
        s = scandump.decode(os.path.join(CAPS, "adf-colour-300.pcap"))
        for pg in s.pages:
            with self.subTest(page=pg.number):
                with open(os.path.join(CAPS, f"adf-colour-300-p{pg.number}.pnm"), "rb") as f:
                    rk, rw, rh, rpx = read_pnm(f.read())
                k, w, h, px = read_pnm(scandump.page_to_pnm(pg))
                self.assertEqual((k, w, h), (rk, rw, rh))
                self.assertGreaterEqual(psnr(px, rpx, 7), 40.0)


if __name__ == "__main__":
    unittest.main(verbosity=2)
