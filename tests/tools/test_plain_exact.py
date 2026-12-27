# SPDX-License-Identifier: GPL-3.0-or-later
"""The plain paper kernel dot for dot against Brother's Linux filter captures.

Renders each test page with Ghostscript as the filter's own script does, runs
the kernel on it with $PLAINDOTS and compares every dot with the capture. The
filter's page area and bands are not the Windows driver's, which the program
follows (test_windows_exact.py): $PLAINDOTS sets them up for this test alone.
Skips without fixtures/private/hbp, gs or $PLAINDOTS.

Pages of text are left out: Ghostscript versions draw glyph edges differently,
so our input already differs from what Brother's filter was given.
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hbpdump  # noqa: E402

CAPS = os.path.join(ROOT, "fixtures", "private", "hbp")
GS = shutil.which("gs")
PLAINDOTS = os.environ.get("PLAINDOTS")

# capture -> (page, colour or mono)
CASES = {
    "base": ("cmyk-patches", "color"),
    "k100": ("k100", "color"),
    "grey-ramp": ("grey-ramp", "color"),
    "rgb-ramp": ("rgb-ramp", "color"),
    "photo-like": ("photo-like", "color"),
    "mono": ("cmyk-patches", "mono"),
    "k100-mono": ("k100", "mono"),
}

W, H = 4808, 6868            # the filter's A4 area at 600 dpi
FIRST = 16720 // hbpdump.ROW_PITCH_UNITS   # its first row, from the page top


def run(cmd, **kw):
    return subprocess.run(cmd, check=True, capture_output=True, **kw).stdout


def render(page):
    """The page as Brother's script has Ghostscript draw it: W x H RGB."""
    with open(os.path.join(CAPS, "ps", page + "-A4.ps"), "rb") as f:
        ps = f.read()
    setup = b"<</ImagingBBox [9 9 586 833] /PageOffset [-9 9]>> setpagedevice\n"
    ppm = run([GS, "-q", "-r600", f"-g{W}x{H}", "-dNOPROMPT", "-dNOPAUSE", "-dBATCH", "-dSAFER",
               "-sDEVICE=ppmraw", "-sstdout=%stderr", "-sOutputFile=-", "-"], input=setup + ps)
    rgb = bytearray(ppm[-W * H * 3:])
    # Brother's Linux filter takes the page's full width as its right ink edge;
    # the Windows driver, which the kernel follows, trims it. One 254-grey pixel prints
    # nothing but moves our edge to where the filter has it.
    if rgb[3 * W - 3:3 * W] == b"\xff\xff\xff":
        rgb[3 * W - 3:3 * W] = b"\xfe\xfe\xfe"
    return bytes(rgb)


def ours(rgb, mode):
    """Like dots(), of the kernel's own output."""
    raw, rb = run([PLAINDOTS, mode, str(W), str(H)], input=rgb), W // 2
    if len(raw) != H // 2 * 4 * rb:
        raise RuntimeError(f"plaindots wrote {len(raw)} bytes")
    out = {}
    for i in range(H // 2 * 4):
        row = raw[i * rb:(i + 1) * rb].rstrip(b"\0")
        if row:
            out[FIRST + i // 4, 0 if mode == "mono" else i % 4] = row
    return out


def dots(path):
    """{(row, plane): unpacked pixels} for page 1; row counts from the page top."""
    with open(path, "rb") as f:
        _, pages = hbpdump.parse(f.read(), keep_rows=True)
    page = pages[0]
    planes = len(hbpdump.planes_for(page))
    out, y = {}, 0
    for ps in page["passes"]:
        y += ps["feed_before"]
        for slot, payload in ps["rows"]:
            row = bytes(hbpdump.unpack_row(payload)).rstrip(b"\0")
            if row:
                out[y // hbpdump.ROW_PITCH_UNITS + slot // planes, slot % planes] = row
    return out


def compare(case):
    """(dots placed by Brother, dots that differ)"""
    page, mode = CASES[case]
    a, b = ours(render(page), mode), dots(os.path.join(CAPS, case + ".hbp"))
    total = differ = 0
    for key in a.keys() | b.keys():
        x, y = a.get(key, b""), b.get(key, b"")
        n = max(len(x), len(y))
        x, y = x.ljust(n, b"\0"), y.ljust(n, b"\0")
        total += sum((v >> 4 > 0) + (v & 15 > 0) for v in y)
        if x != y:
            differ += sum((v >> 4 != w >> 4) + (v & 15 != w & 15) for v, w in zip(x, y))
    return total, differ


@unittest.skipUnless(os.path.isdir(CAPS), "fixtures/private/hbp absent")
@unittest.skipUnless(PLAINDOTS, "PLAINDOTS unset (run through meson test)")
@unittest.skipUnless(GS, "gs (Ghostscript) not installed")
class TestPlainExact(unittest.TestCase):
    def test_every_dot(self):
        with concurrent.futures.ProcessPoolExecutor(4) as ex:
            for case, (total, differ) in zip(CASES, ex.map(compare, CASES)):
                with self.subTest(case=case):
                    self.assertGreater(total, 0)
                    self.assertEqual(differ, 0, f"of {total} dots")


if __name__ == "__main__":
    unittest.main()
