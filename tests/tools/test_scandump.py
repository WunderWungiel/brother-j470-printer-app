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
        self.assertEqual(len(flatbed_cases()), 18)

    def test_reconstruct_matches_scanimage(self):
        for case, mode, dpi, sub in flatbed_cases():
            with self.subTest(case=case):
                s = scandump.decode(os.path.join(CAPS, case + ".pcap"))
                self.assertEqual(len(s.pages), 1)
                with open(os.path.join(CAPS, case + ".pnm"), "rb") as f:
                    rk, rw, rh, rpx = read_pnm(f.read())
                k, w, h, px = read_pnm(scandump.page_to_pnm(s.pages[0]))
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
                self.assertEqual(f["R"], f"{dpi},{dpi}")
                self.assertEqual(f["M"], MODE_CODE[mode])
                a = [int(v) for v in f["A"].split(",")]
                px = lambda mm: mm * dpi / 25.4  # noqa: E731
                # brscan4 aligns x to 16 px and shifts the origin by ~2.4 mm (x)
                # and ~2.1 mm (y) into device coordinates (see scan.md).
                self.assertEqual((a[0] % 16, a[2] % 16), (0, 0), f"A={a}")
                if sub:
                    # asked: 50x50 mm box at 20,20 mm
                    self.assertLessEqual(abs((a[2] - a[0]) - px(50)), 16, f"A={a}")
                    self.assertLessEqual(abs((a[3] - a[1]) - px(50)), 2, f"A={a}")
                    self.assertLessEqual(abs(a[0] - px(20)), px(4), f"A={a}")
                    self.assertLessEqual(abs(a[1] - px(20)), px(3), f"A={a}")
                else:
                    self.assertEqual(a[:2], [0, 0])
                    self.assertGreater(a[2], 200 * dpi / 25.4)  # wider than 200 mm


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
    unittest.main()
