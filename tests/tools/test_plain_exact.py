# SPDX-License-Identifier: GPL-3.0-or-later
"""Plain paper dot for dot against Brother's filter captures.

Renders each test page with Ghostscript, encodes it with `$BRJ hbp` and
compares every dot with the capture. Skips without fixtures/private/hbp, gs or
$BRJ, like test_hbp_encoder.py.

Pages of text are left out: Ghostscript versions draw glyph edges differently,
so our input already differs from what Brother's filter was given.
"""
import concurrent.futures
import os
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import hbpdump  # noqa: E402

CAPS = os.path.join(ROOT, "fixtures", "private", "hbp")
GS = shutil.which("gs")
BRJ = os.environ.get("BRJ")

# capture -> (page, extra options)
CASES = {
    "base": ("cmyk-patches", []),
    "k100": ("k100", []),
    "grey-ramp": ("grey-ramp", []),
    "rgb-ramp": ("rgb-ramp", []),
    "photo-like": ("photo-like", []),
    "mono": ("cmyk-patches", ["print-color-mode=monochrome"]),
    "k100-mono": ("k100", ["print-color-mode=monochrome"]),
}

W, H = 4808, 6868            # A4's imageable area at 600 dpi (libbrj/model.c)
LEFT, TOP = 75, 74
PAGE_W, PAGE_H = 4960, 7016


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
    # the Windows driver, which we follow, trims it. One 254-grey pixel prints
    # nothing but moves our edge to where the filter has it.
    if rgb[3 * W - 3:3 * W] == b"\xff\xff\xff":
        rgb[3 * W - 3:3 * W] = b"\xfe\xfe\xfe"
    return bytes(rgb)


def pwg(rgb):
    """rgb inside a white A4 page, as an uncompressed-style PWG raster."""
    head = run([GS, "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-sDEVICE=pwgraster", "-r600",
                f"-g{PAGE_W}x{PAGE_H}", "-dcupsColorSpace=19", "-dcupsBitsPerColor=8",
                "-sOutputFile=-", "-c", "showpage"])[:4 + 1796]

    def line(px):
        out = [b"\0"]   # not repeated
        for i in range(0, len(px), 384):
            run_ = px[i:i + 384]
            out += [bytes([257 - len(run_) // 3]), run_]
        return b"".join(out)

    white = b"\xff" * (3 * PAGE_W)
    pad_l, pad_r = white[:3 * LEFT], white[:3 * (PAGE_W - LEFT - W)]
    blank, out = line(white), [head]
    for y in range(PAGE_H):
        k = (y - TOP) * W * 3
        out.append(line(pad_l + rgb[k:k + 3 * W] + pad_r) if TOP <= y < TOP + H else blank)
    return b"".join(out)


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
    page, opts = CASES[case]
    with tempfile.TemporaryDirectory(prefix="brj-exact-") as tmp:
        src, ours = os.path.join(tmp, "p.pwg"), os.path.join(tmp, "o.hbp")
        with open(src, "wb") as f:
            f.write(pwg(render(page)))
        run([BRJ, "hbp", src, ours] + [a for o in opts for a in ("-o", o)])
        a, b = dots(ours), dots(os.path.join(CAPS, case + ".hbp"))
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
@unittest.skipUnless(BRJ, "BRJ unset (run through meson test)")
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
