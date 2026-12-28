# SPDX-License-Identifier: GPL-3.0-or-later
"""`brj scan` against tests/integration/fake54921.py.

Synthetic tests always run: the fake plays a scripted grey device.
Replay tests feed brscan4's captures (fixtures/private/scan, gitignored)
back to `brj scan`. The fake checks that every request is byte-identical
to brscan4's; the test compares our image with brscan4's. They skip when
the captures are absent.

meson sets $BRJ to the brj executable.
"""
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import zlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(ROOT, "tools"))
from test_scandump import psnr, read_pnm  # noqa: E402
import scandump  # noqa: E402

FAKE = os.path.join(ROOT, "tests", "integration", "fake54921.py")
BRJ = os.environ.get("BRJ")
CAPS = os.path.join(ROOT, "fixtures", "private", "scan")
HAVE_CAPS = os.path.isdir(CAPS)
CASE_RE = re.compile(r"^fb-(colour|grey|lineart)-(\d+)(-sub)?$")
CLI_MODE = {"colour": "color", "grey": "gray", "lineart": "lineart"}
NATIVE_DPI = {100, 150, 200, 300, 400, 600}  # model caps (scan.md §3)
TIMEOUT = 120

# 64x20 px at 100 dpi: x 0..18.4 mm -> 0..64, y 0..7.25 mm -> 0..20 (scan.md §5).
AREA_64x20 = "0,0,18.4,7.25"


class Fake:
    """fake54921.py on a free port; waits for its 'listening' line."""

    def __init__(self, *args):
        self.p = subprocess.Popen([sys.executable, "-I", FAKE, "--port", "0", *args],
                                  stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.p.stdout.readline()
        m = re.match(r"listening (\d+)", line)
        if not m:
            self.p.kill()
            raise RuntimeError(f"fake did not start: {line!r} {self.p.stderr.read()}")
        self.port = int(m.group(1))

    def wait(self, timeout=TIMEOUT):
        """Exit code and stderr of a replay fake."""
        try:
            self.p.wait(timeout)
        except subprocess.TimeoutExpired:
            self.p.kill()
            self.p.wait()
            return None, self.p.stderr.read()
        return self.p.returncode, self.p.stderr.read()

    def stop(self):
        if self.p.poll() is None:
            self.p.kill()
        self.p.wait()
        self.p.stdout.close()
        self.p.stderr.close()


def brj_scan(port, *args, cwd=None):
    return subprocess.run([BRJ, "scan", "--host", "127.0.0.1", "--port", str(port), *args],
                          capture_output=True, text=True, timeout=TIMEOUT, cwd=cwd)


def png_ihdr(path):
    with open(path, "rb") as f:
        data = f.read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "not a PNG"
    w, h, depth, ctype = struct.unpack(">IIBB", data[16:26])
    return w, h, depth, ctype


def png_gray8_rows(path):
    """Rows of a non-interlaced Gray8 PNG (filters undone)."""
    with open(path, "rb") as f:
        data = f.read()
    w, h, _, _ = png_ihdr(path)
    idat, p = b"", 8
    while p < len(data):
        n = struct.unpack(">I", data[p:p + 4])[0]
        if data[p + 4:p + 8] == b"IDAT":
            idat += data[p + 8:p + 8 + n]
        p += 12 + n
    raw, rows, prev = zlib.decompress(idat), [], bytes(w)
    for y in range(h):
        ft, line = raw[y * (w + 1)], bytearray(raw[y * (w + 1) + 1:(y + 1) * (w + 1)])
        for x in range(w):
            a = line[x - 1] if x else 0
            b, c = prev[x], prev[x - 1] if x else 0
            if ft == 1:
                line[x] = (line[x] + a) & 255
            elif ft == 2:
                line[x] = (line[x] + b) & 255
            elif ft == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif ft == 4:
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if pa <= pb and pa <= pc else b if pb <= pc else c
                line[x] = (line[x] + pr) & 255
        rows.append(bytes(line))
        prev = bytes(line)
    return rows


@unittest.skipUnless(BRJ, "$BRJ not set")
class TestSynthetic(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="brj-scan-")
        self.fakes = []

    def tearDown(self):
        for f in self.fakes:
            f.stop()
        shutil.rmtree(self.dir)

    def fake(self, *args):
        f = Fake("synth", *args)
        self.fakes.append(f)
        return f

    def path(self, name):
        return os.path.join(self.dir, name)

    def test_flatbed_png(self):
        f = self.fake("--pages", "1", "--rows", "20")
        r = brj_scan(f.port, "--source", "flatbed", "--mode", "gray", "--resolution", "100",
                     "--area", AREA_64x20, "-o", self.path("out.png"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(png_ihdr(self.path("out.png")), (64, 20, 8, 0))
        rows = png_gray8_rows(self.path("out.png"))
        self.assertEqual(rows[0][0], 0)       # the gradient runs dark to light
        self.assertGreater(rows[0][63], 200)
        self.assertIn("page 1: 64x20, 100 dpi ->", r.stderr)

    def test_synth_delays(self):
        for option, delay, minimum in (("--row-delay-ms", "50", 1),
                                       ("--greeting-delay-ms", "1000", 2)):
            with self.subTest(option=option):
                f = self.fake("--rows", "20", option, delay)
                start = time.monotonic()
                r = brj_scan(f.port, "--source", "flatbed", "--mode", "gray",
                             "--resolution", "100", "--area", AREA_64x20,
                             "-o", self.path("delayed.png"))
                self.assertEqual(r.returncode, 0, r.stderr)
                self.assertGreaterEqual(time.monotonic() - start, minimum)

    def test_adf_pages_naming(self):
        f = self.fake("--adf", "3", "--rows", "20")
        r = brj_scan(f.port, "--mode", "gray", "--resolution", "100",
                     "-o", self.path("scan.pnm"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sorted(os.listdir(self.dir)), ["scan-2.pnm", "scan-3.pnm", "scan.pnm"])
        for name in os.listdir(self.dir):
            with open(self.path(name), "rb") as fh:
                kind, w, h, _ = read_pnm(fh.read())
            self.assertEqual((kind, w, h), ("P5", 832, 20))  # cropped to the rows sent

        f = self.fake("--adf", "3", "--rows", "20")
        sub = self.path("pct")
        os.mkdir(sub)
        r = brj_scan(f.port, "--mode", "gray", "--resolution", "100",
                     "-o", os.path.join(sub, "p%d.pgm"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sorted(os.listdir(sub)), ["p1.pgm", "p2.pgm", "p3.pgm"])

    def test_windows_profile(self):
        f = self.fake("--rows", "20")
        r = brj_scan(f.port, "--profile", "windows-wia", "--source", "flatbed", "--mode", "gray",
                     "--resolution", "100", "--brightness", "30", "-o", self.path("w.png"))
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(png_ihdr(self.path("w.png")), (850, 1169, 8, 0))
        rows = png_gray8_rows(self.path("w.png"))
        self.assertEqual(set(rows[2]), {255})      # margin
        self.assertEqual(rows[3][2:4], b"\xff\x00")
        # Column 796 of the 848 sent is 239 on the wire, less 2 per step of brightness.
        self.assertEqual(max(rows[3][3:800]), 239 - 40)

    def test_twain_feeder_odd_width(self):
        # The centred A4 frame asks for 4912 columns, one fewer than the page has.
        f = self.fake("--adf", "1", "--rows", "20")
        r = brj_scan(f.port, "--profile", "windows-twain", "--source", "adf", "--mode", "gray",
                     "--resolution", "600", "--area", "0,0,210,297", "-o", self.path("t.pnm"))
        self.assertEqual(r.returncode, 0, r.stderr)
        with open(self.path("t.pnm"), "rb") as fh:
            kind, w, h, data = read_pnm(fh.read())
        self.assertEqual((kind, w, h), ("P5", 4913, 6968))
        self.assertEqual(bytes(data)[4912], 255)  # the missing column is white

    def test_profile_errors(self):
        r = brj_scan(1, "--profile", "windows", "-o", self.path("w.png"))
        self.assertEqual(r.returncode, 2)
        r = brj_scan(1, "--profile", "windows-twain", "--area", "10,0,50,50",
                     "-o", self.path("w.png"))
        self.assertEqual(r.returncode, 2)
        self.assertIn("offset", r.stderr)

    def test_busy_message(self):
        f = self.fake("--busy")
        r = brj_scan(f.port, "--mode", "gray", "-o", self.path("out.png"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("busy", r.stderr)
        self.assertIn("brj: scan failed: ", r.stderr)
        self.assertEqual(os.listdir(self.dir), [])

    def test_adf_empty_message(self):
        f = self.fake()
        r = brj_scan(f.port, "--source", "adf", "--mode", "gray", "-o", self.path("out.png"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("feeder", r.stderr)
        self.assertEqual(os.listdir(self.dir), [])

    def test_flatbed_refuses_loaded_feeder(self):
        f = self.fake("--adf", "1")
        r = brj_scan(f.port, "--source", "flatbed", "--mode", "gray", "-o", self.path("o.png"))
        self.assertEqual(r.returncode, 1)
        self.assertIn("remove it", r.stderr)
        self.assertEqual(os.listdir(self.dir), [])

    def test_drop_leaves_no_partial_file(self):
        f = self.fake("--adf", "2", "--rows", "20", "--drop-after-rows", "30")
        r = brj_scan(f.port, "--mode", "gray", "--resolution", "100",
                     "-o", self.path("scan.pnm"))
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("brj: scan failed: connection lost", r.stderr)
        self.assertEqual(os.listdir(self.dir), ["scan.pnm"])

    def test_usage(self):
        for args in (["--mode", "sepia", "-o", "x.png"],
                     ["--mode", "gray"],                       # no -o
                     ["--source", "glass", "-o", "x.png"],
                     ["--resolution", "3x", "-o", "x.png"],
                     ["--area", "1,2,3", "-o", "x.png"],
                     ["-o", "x.tiff"],                         # unknown format
                     ["--mode", "lineart", "-o", "x.jpg"],     # JPEG cannot hold line-art
                     ["--bogus", "-o", "x.png"],
                     # request errors that need no scanner: refused before connecting
                     ["--brightness", "200", "-o", "x.png"],
                     ["--contrast", "-1", "-o", "x.png"],
                     ["--resolution", "1200", "-o", "x.png"],
                     ["--area", "-1,0,10,10", "-o", "x.png"],
                     ["--area", "10,10,0,5", "-o", "x.png"],
                     ["--area", "10,10,0,0", "-o", "x.png"]):
            r = brj_scan(1, *args, cwd=self.dir)
            self.assertEqual(r.returncode, 2, (args, r.stderr))
        self.assertEqual(os.listdir(self.dir), [])

    def test_bad_request_says_why(self):
        r = brj_scan(1, "--resolution", "1200", "-o", self.path("x.png"))
        self.assertEqual(r.returncode, 2)
        self.assertIn("1200 dpi", r.stderr)
        r = brj_scan(1, "--area", "10,10,0,5", "-o", self.path("x.png"))
        self.assertEqual(r.returncode, 2)
        self.assertIn("no width or height", r.stderr)

    def test_no_pages_fails(self):
        f = self.fake("--pages", "0")
        r = brj_scan(f.port, "--source", "flatbed", "--mode", "gray", "-o", self.path("o.png"))
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("no pages", r.stderr)
        self.assertEqual(os.listdir(self.dir), [])

def flatbed_cases():
    if not HAVE_CAPS:
        return []
    out = []
    for f in sorted(os.listdir(CAPS)):
        m = CASE_RE.match(f[:-5]) if f.endswith(".pcap") else None
        if m and int(m.group(2)) in NATIVE_DPI:
            out.append((f[:-5], m.group(1), int(m.group(2)), bool(m.group(3))))
    return out


def load_pnm(path):
    with open(path, "rb") as f:
        return read_pnm(f.read())


@unittest.skipUnless(BRJ, "$BRJ not set")
@unittest.skipUnless(HAVE_CAPS, "fixtures/private/scan absent")
class TestReplay(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.mkdtemp(prefix="brj-replay-")

    def tearDown(self):
        shutil.rmtree(self.dir)

    def replay(self, case, *args):
        """Runs brj scan against the case's capture: (brj result, fake exit, fake stderr)."""
        f = Fake("replay", os.path.join(CAPS, case + ".pcap"))
        try:
            r = brj_scan(f.port, *args)
            code, err = f.wait()
        finally:
            f.stop()
        return r, code, err

    def test_replay_flatbed(self):
        cases = flatbed_cases()
        self.assertTrue(cases)
        for case, mode, dpi, sub in cases:
            with self.subTest(case=case):
                out = os.path.join(self.dir, case + ".pnm")
                args = ["--source", "flatbed", "--mode", CLI_MODE[mode],
                        "--resolution", str(dpi), "-o", out]
                if sub:
                    args[0:0] = ["--area", "20,20,50,50"]
                r, code, ferr = self.replay(case, *args)
                self.assertEqual(code, 0, f"requests differ from brscan4:\n{ferr}")
                self.assertEqual(r.returncode, 0, r.stderr)
                ours, theirs = load_pnm(out), load_pnm(os.path.join(CAPS, case + ".pnm"))
                self.assertEqual(ours[:3], theirs[:3])
                if mode != "colour":
                    self.assertEqual(ours[3], theirs[3])
                else:
                    sess = scandump.decode(os.path.join(CAPS, case + ".pcap"))
                    pg = sess.pages[0]
                    intact = pg.chunks[-1][4] == pg.height
                    if intact:
                        self.assertEqual(ours[3], theirs[3])
                    else:
                        self.assertGreaterEqual(psnr(ours[3], theirs[3], 7), 40)

    def check_adf(self, case, mode, ext, heights):
        pages = sorted(f for f in os.listdir(CAPS) if re.match(case + r"-p\d+\.pnm$", f))
        self.assertTrue(pages)
        out = os.path.join(self.dir, "p%d." + ext)
        r, code, ferr = self.replay(case, "--source", "adf", "--mode", mode,
                                    "--resolution", "300", "-o", out)
        self.assertEqual(code, 0, f"requests differ from brscan4:\n{ferr}")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertEqual(sorted(os.listdir(self.dir)),
                         sorted(f"p{n}.{ext}" for n in range(1, len(pages) + 1)))
        for n in range(1, len(pages) + 1):
            kind, w, h, px = load_pnm(out % n)
            tk, tw, th, tpx = load_pnm(os.path.join(CAPS, f"{case}-p{n}.pnm"))
            self.assertEqual((kind, w), (tk, tw))
            if heights:
                self.assertEqual(h, heights[n - 1])
            stride = len(px) // h
            self.assertGreaterEqual(psnr(px, tpx[:h * stride], 7), 40, f"page {n}")

    def test_replay_adf(self):
        self.check_adf("adf-colour-300", "color", "ppm", [3530, 3531, 3534])

    def test_replay_adf_grey(self):
        sess = scandump.decode(os.path.join(CAPS, "adf-grey-300.pcap"))
        self.check_adf("adf-grey-300", "gray", "pgm", [len(p.rows) for p in sess.pages])

    def test_replay_adf_lineart(self):
        sess = scandump.decode(os.path.join(CAPS, "adf-lineart-300.pcap"))
        self.check_adf("adf-lineart-300", "lineart", "pbm", [len(p.rows) for p in sess.pages])

    def test_replay_adf_empty(self):
        out = os.path.join(self.dir, "out.png")
        r, code, ferr = self.replay("adf-empty", "--source", "adf", "--mode", "color",
                                    "--resolution", "300", "-o", out)
        self.assertEqual(r.returncode, 1)
        self.assertIn("feeder", r.stderr)
        self.assertEqual(code, 0, ferr)
        self.assertEqual(os.listdir(self.dir), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
