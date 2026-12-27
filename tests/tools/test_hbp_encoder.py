# SPDX-License-Identifier: GPL-3.0-or-later
"""Our HBP encoder (`brj hbp`) against captures of Brother's Linux filter.

For each manifest case whose options map to an IPP request, the case's
PostScript page is rendered to PWG raster with Ghostscript and encoded with
`$BRJ hbp`. Headers, page areas and passes follow the Windows driver
(test_windows_exact.py) and differ from the filter's. What must agree is what
ends up on the paper: where the ink is, and how much of it.

Skips when fixtures/private/hbp or gs is absent, or $BRJ is unset; meson
sets $BRJ to the brj executable, and a $BRJ that is not one fails.
"""
import concurrent.futures
import json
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
MANIFEST = os.path.join(CAPS, "manifest.json")
GS = shutil.which("gs")

# Brother PageSize (without the _B/_S suffix) -> PWG media keyword.
PT_MEDIA = {
    "A4": "iso_a4_210x297mm", "BrA4": "iso_a4_210x297mm",
    "A5": "iso_a5_148x210mm",
    "A6": "iso_a6_105x148mm", "BrA6": "iso_a6_105x148mm",
    "Letter": "na_letter_8.5x11in", "BrLetter": "na_letter_8.5x11in",
    "Executive": "na_executive_7.25x10.5in",
    "Env10": "na_number-10_4.125x9.5in",
    "EnvC5": "iso_c5_162x229mm",
    "EnvDL": "iso_dl_110x220mm",
    "EnvMonarch": "na_monarch_3.875x7.5in",
    "BrIndexC5x8": "na_index-5x8_5x8in",
    "BrPhoto2L": "na_5x7_5x7in",
    "BrPhotoL": "oe_photo-l_3.5x5in",
    "BrPostC4x6": "na_index-4x6_4x6in",
}
# Brother MediaType -> PWG media-type (libbrj/model.c media types). PlainDuplex is
# plain paper; two-sided comes from the separate `duplex` option.
MD_TYPE = {
    "Plain": "stationery", "PlainDuplex": "stationery",
    "Inkjet": "stationery-inkjet",
    "BrotherBP60Matte": "photographic-matte",
    "Glossy": "photographic-glossy",
    "BrotherGlossyR": "photographic-high-gloss",
    "Transparencies": "transparency",
}
SIDES = {"DuplexNoTumble": "two-sided-long-edge", "DuplexTumble": "two-sided-short-edge"}

# Brother settings with no IPP equivalent: these cases are not compared.
SKIP_PREFIXES = ("cm-", "jpeg-")
SKIP_CASES = {"ce-on", "dither", "sd-on", "q-plainfast", "duplex-long-d1", "duplex-long-d2"}

INK_PAGES = ("edge-marks", "square-0in", "square-1in", "square-2in")

# Our raster comes from Ghostscript, Brother's from its own filter chain.
# Their edges disagree by up to one 600-dpi input line, so positions are
# compared to within 1/120 in.
TOL = 5                                      # 600-dpi pixels

# The filter's printable areas, by HBP size code: top, width and height at
# 600 dpi, then width and height borderless. Its left margin is 75; borderless
# areas start at (8, 8). On envelopes it leaves another 41 pixels white on the
# left, and some on the right: here are the widths it uses.
FILTER_AREAS = {
    1: (74, 4808, 6868, 4944, 7000), 0: (76, 4952, 6452, 5088, 6584), 3: (76, 4200, 6152, 0, 0),
    7: (73, 3352, 4808, 0, 0), 11: (76, 2328, 3352, 2464, 3484), 20: (76, 2256, 3452, 2384, 3584),
    19: (76, 2856, 4652, 2984, 4784), 24: (76, 1952, 2852, 2088, 2984),
    25: (73, 2840, 4060, 2976, 4200), 12: (517, 2243, 4668, 0, 0), 10: (517, 2365, 4168, 0, 0),
    13: (517, 2093, 3468, 0, 0), 6: (514, 3593, 4376, 0, 0),
}
ENVELOPES = (12, 10, 13, 6)


def areas(code, borderless):
    """(left, top, width, height) of the filter's area, and our corner (left, top)."""
    top, w, h, blw, blh = FILTER_AREAS[code]
    if borderless:
        return (8, 8, blw, blh), (-62 if code else -38, -62)
    if code in ENVELOPES:
        return (116, top, w, h), (68, 516)
    return (75, top, w, h), (68, 68)


def request_for(case):
    """brj `-o key=value` list for a manifest case, or None if it has no mapping."""
    name, opts = case["case"], case["options"]
    if name in SKIP_CASES or name.startswith(SKIP_PREFIXES):
        return None
    out = []
    pt = opts.get("pt", "A4")
    base, _, border = pt.partition("_")
    if base not in PT_MEDIA:
        return None
    out.append("media=" + PT_MEDIA[base])
    out.append("borderless=" + ("true" if border == "B" else "false"))
    md = opts.get("md")
    if opts.get("thick") == "Thick":
        if md not in (None, "Plain"):
            return None
        out.append("media-type=stationery-heavyweight")
    elif md is not None:
        if md not in MD_TYPE:
            return None
        out.append("media-type=" + MD_TYPE[md])
    if opts.get("corm") == "Mono":
        out.append("print-color-mode=monochrome")
    if "duplex" in opts:
        out.append("sides=" + SIDES[opts["duplex"]])
    if opts.get("bidir") == "OFF":
        return None                                   # no job option asks for it
    return out


def _run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} -> {r.returncode}: {r.stderr.strip()}")
    return r


def ink_bbox(pages):
    """Per page: (x0, x1, y0, y1) of inked pixels, or None for a blank page.

    x in device pixels, y in feed units (1/24000 in): the pass's cumulative
    feed plus the row's nozzle offset.
    """
    out = []
    for page in pages:
        planes = len(hbpdump.planes_for(page))
        bpp = hbpdump.bits_per_pixel(page)
        ppb = 8 // bpp
        mask = (1 << bpp) - 1
        x0 = y0 = None
        x1 = y1 = -1
        y = 0
        for ps in page["passes"]:
            y += ps["feed_before"]
            for slot, payload in ps["rows"]:
                row = bytes(hbpdump.unpack_row(payload))
                n = len(row.rstrip(b"\0"))
                if not n:
                    continue
                i = len(row) - len(row.lstrip(b"\0"))
                first = next(k for k in range(ppb) if (row[i] >> (8 - bpp * (k + 1))) & mask)
                last = max(k for k in range(ppb) if (row[n - 1] >> (8 - bpp * (k + 1))) & mask)
                px0, px1 = i * ppb + first, (n - 1) * ppb + last
                ry = y + (slot // planes) * hbpdump.ROW_PITCH_UNITS
                x0 = px0 if x0 is None else min(x0, px0)
                x1 = max(x1, px1)
                y0 = ry if y0 is None else min(y0, ry)
                y1 = max(y1, ry)
        out.append(None if x0 is None else (x0, x1, y0, y1))
    return out


def ink_on_paper(pages, ours):
    """ink_bbox() in 600-dpi pixels from the paper's corner, cut to the filter's area."""
    out = []
    for page, box in zip(pages, ink_bbox(pages)):
        h = page["header"]
        borderless = h["margins"][0] < 60
        (l, t, w, hgt), corner = areas(h["size_code"], borderless)
        if box is None:
            out.append(None)
            continue
        hq = hbpdump.bits_per_pixel(page) == 2
        first = 16165 if hq else 16720 if h["P"][1] == 1 else 16800
        left, top = corner if ours else (75 if h["size_code"] in ENVELOPES else l, t)
        x = [left + v / (2 if hq else 1) for v in box[:2]]
        y = [top + (v - first) / 40 for v in box[2:]]
        out.append([min(max(v, lo), hi) for v, lo, hi in
                    zip(x + y, (l, l, t, t), (l + w, l + w, t + hgt, t + hgt))])
    return out


def examine(args):
    """Decodes a file once: (strict errors, ink on paper, ink in boxes)."""
    path, ours, position, boxes = args
    with open(path, "rb") as f:
        _, pages = hbpdump.parse(f.read(), keep_rows=True)
    return (hbpdump.strict_row_errors(pages) if ours else [],
            ink_on_paper(pages, ours) if position else None,
            ink_in_boxes(pages, boxes) if boxes else None,
            wide_enough(pages) if boxes else False)


def wide_enough(pages):
    """Whether the 280 pt grid of cmyk-patches is on the page as a whole."""
    x0, x1, y0, y1 = ink_bbox(pages[:1])[0]
    dpi = 1200 if hbpdump.bits_per_pixel(pages[0]) == 2 else 600
    return (x1 - x0) * 72 / dpi >= 275 and (y1 - y0) * 72 / hbpdump.FEED_UNITS_PER_INCH >= 275


def _level_sums(bpp):
    """byte -> sum of its pixel levels."""
    mask = (1 << bpp) - 1
    return [sum((b >> s) & mask for s in range(0, 8, bpp)) for b in range(256)]


def ink_in_boxes(pages, boxes):
    """Page 1: ink per plane in each box: mean dot size, as a fraction of the
    top one, times dots per 1/300 in.

    boxes are (x0, x1, y0, y1) in points relative to the top-left of the
    page's inked area. Returns a list (one per box) of dicts plane -> fraction.
    """
    page = pages[0]
    x0, _, y0, _ = ink_bbox(pages[:1])[0]
    planes = hbpdump.planes_for(page)
    bpp = hbpdump.bits_per_pixel(page)
    ppb = 8 // bpp
    top = (1 << bpp) - 1 if hbpdump.bits_per_pixel(page) == 2 else 4
    dpi = 1200 if hbpdump.bits_per_pixel(page) == 2 else 600
    lut = _level_sums(bpp)
    acc = [dict.fromkeys(planes, 0) for _ in boxes]
    y = 0
    for ps in page["passes"]:
        y += ps["feed_before"]
        for slot, payload in ps["rows"]:
            ry = (y + (slot // len(planes)) * hbpdump.ROW_PITCH_UNITS - y0) \
                * 72 / hbpdump.FEED_UNITS_PER_INCH
            row = None
            for i, (bx0, bx1, by0, by1) in enumerate(boxes):
                if by0 <= ry < by1:
                    row = row or hbpdump.unpack_row(payload)
                    b0 = (x0 + round(bx0 * dpi / 72)) // ppb
                    b1 = (x0 + round(bx1 * dpi / 72)) // ppb
                    acc[i][planes[slot % len(planes)]] += sum(lut[b] for b in row[b0:b1])
    out = []
    for a, (bx0, bx1, by0, by1) in zip(acc, boxes):
        area = (bx1 - bx0) * (by1 - by0) * (300 / 72) ** 2
        out.append({pl: v / (area * top) for pl, v in a.items()})
    return out


# cmyk-patches (tools/rig/print/pages.py): 120 pt squares C, M / Y, K with
# 40 pt gaps. Boxes keep 15 pt clear of each edge.
PATCH_BOXES = [(15, 105, 15, 105), (175, 265, 15, 105), (15, 105, 175, 265), (175, 265, 175, 265)]
BLACK_PAGES = ("k100", "square-0in", "square-1in", "square-2in")
INK_TOL = 0.10   # relative


@unittest.skipUnless(os.path.exists(MANIFEST), "fixtures/private/hbp absent")
@unittest.skipUnless(os.environ.get("BRJ"), "BRJ unset (run through meson test)")
@unittest.skipUnless(GS, "gs (Ghostscript) not installed")
class TestEncoderVsBrother(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        brj = os.environ.get("BRJ")
        if not brj or not os.access(brj, os.X_OK):
            raise RuntimeError(f"BRJ must name the brj executable (got {brj!r})")
        with open(MANIFEST) as f:
            manifest = json.load(f)
        cls.tmp = tempfile.mkdtemp(prefix="brj-enc-")
        cls.cases = [(c, request_for(c)) for c in manifest]
        cls.cases = [(c, o) for c, o in cls.cases if o is not None]

        def render(key):
            page, size, mono = key
            out = os.path.join(cls.tmp, f"{page}-{size}-{'g' if mono else 'c'}.pwg")
            _run([GS, "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-sDEVICE=pwgraster", "-r600",
                  # what PAPPL hands the driver: 8-bit sRGB, or sGray for monochrome
                  f"-dcupsColorSpace={18 if mono else 19}", "-dcupsBitsPerColor=8",
                  "-sOutputFile=" + out, os.path.join(CAPS, "ps", f"{page}-{size}.ps")])
            return key, out

        def encode(item):
            case, opts = item
            mono = "print-color-mode=monochrome" in opts
            src = rasters[(case["page"], case["size"], mono)]
            out = os.path.join(cls.tmp, case["case"] + ".hbp")
            cmd = [brj, "hbp", src, out]
            for o in opts:
                cmd += ["-o", o]
            _run(cmd)
            return case["case"], out

        keys = {(c["page"], c["size"], "print-color-mode=monochrome" in o) for c, o in cls.cases}
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
            rasters = dict(ex.map(render, sorted(keys)))
            cls.ours = dict(ex.map(encode, cls.cases))

        # Every one of our files is decoded once, and Brother's where needed.
        jobs = []
        for c, _ in cls.cases:
            position = c["page"] in INK_PAGES
            boxes = (PATCH_BOXES if c["page"] == "cmyk-patches"
                     else [(0, 30, 0, 30)] if c["page"] in BLACK_PAGES else None)
            jobs.append((cls.ours[c["case"]], True, position, boxes))
            if position or boxes:
                jobs.append((os.path.join(CAPS, c["case"] + ".hbp"), False, position, boxes))
        with concurrent.futures.ProcessPoolExecutor() as ex:
            cls.seen = dict(zip([j[:2] for j in jobs], ex.map(examine, jobs)))

    def both(self, name):
        return (self.seen[self.ours[name], True],
                self.seen[os.path.join(CAPS, name + ".hbp"), False])

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_mapped_cases(self):
        # Guard against the skip list quietly swallowing the matrix.
        self.assertGreaterEqual(len(self.cases), 100)

    def test_ink_position(self):
        for case, opts in self.cases:
            if case["page"] not in INK_PAGES:
                continue
            with self.subTest(case=case["case"], opts=opts):
                (_, ours, *_), (_, theirs, *_) = self.both(case["case"])
                self.assertEqual(len(ours), len(theirs), "page count")
                for i, (o, t) in enumerate(zip(ours, theirs), 1):
                    self.assertEqual(o is None, t is None, f"page {i} blank")
                    if t is not None:
                        self.assertLessEqual(max(abs(a - b) for a, b in zip(o, t)), TOL,
                                             f"page {i}: ours {o} Brother {t}")

    def test_solid_ink(self):
        # A solid C, M or Y patch on plain paper carries the ink of Brother's
        # Linux filter on its own plane, and pure black its total. On other
        # paper the Windows driver, which we follow, mixes other colours than
        # the filter: test_windows_exact.py covers those (hbp.md §7.7).
        # Over-inking cockles plain paper into the head
        # (docs/acceptance/printing.md, Step 2).
        checked = 0
        for case, opts in self.cases:
            patches = case["page"] == "cmyk-patches"
            if not patches and case["page"] not in BLACK_PAGES:
                continue
            if not any(o.startswith("media-type=stationery") and o != "media-type=stationery-inkjet"
                       for o in opts) and any(o.startswith("media-type=") for o in opts):
                continue
            with self.subTest(case=case["case"], opts=opts):
                (_, _, o, _), (_, _, t, whole) = self.both(case["case"])
                if patches:
                    if not whole or "C" not in t[0]:
                        continue   # patches clipped, or one K plane
                    for i, pl in enumerate("CMY"):
                        msg = f"{pl} patch: ours {o[i]} Brother {t[i]}"
                        self.assertLessEqual(abs(o[i][pl] - t[i][pl]), INK_TOL * t[i][pl], msg)
                else:
                    a, b = sum(o[0].values()), sum(t[0].values())
                    self.assertLessEqual(abs(a - b), INK_TOL * b, f"black: ours {o} Brother {t}")
                checked += 1
        self.assertGreaterEqual(checked, 20)

    def test_strict(self):
        for case, _ in self.cases:
            with self.subTest(case=case["case"]):
                self.assertEqual(self.seen[self.ours[case["case"]], True][0], [])


@unittest.skipUnless(os.environ.get("BRJ"), "BRJ unset (run through meson test)")
@unittest.skipUnless(GS, "gs (Ghostscript) not installed")
class TestCalibrationCoverage(unittest.TestCase):
    def test_encoded_patches_carry_the_fitted_ink(self):
        """page -> brj hbp -> decoded drops: the ink docs/calibration/
        stationery-fit.json asks for, for all 119 patches."""
        sys.path.insert(0, os.path.join(ROOT, "tools", "rig", "print"))
        import inkchart
        import measure
        import pages

        with tempfile.TemporaryDirectory(prefix="brj-cal-") as tmp:
            ps = os.path.join(tmp, "calibration.ps")
            pwg = os.path.join(tmp, "calibration.pwg")
            hbp = os.path.join(tmp, "calibration.hbp")
            pages.main(["pages.py", "scan-patches", ps])
            _run([GS, "-q", "-dSAFER", "-dBATCH", "-dNOPAUSE", "-sDEVICE=pwgraster",
                  "-r300", "-dcupsColorSpace=19", "-dcupsBitsPerColor=8",
                  "-sOutputFile=" + pwg, ps])
            _run([os.environ["BRJ"], "hbp", pwg, hbp,
                  "-o", "media=iso_a4_210x297mm", "-o", "media-type=stationery",
                  "-o", "print-color-mode=color", "-o", "print-quality=normal",
                  "-o", "brother-color-match=printer"])
            ours = measure.measure(hbp, "calibration")["patches"]
        layout = pages.calibration_layout(*pages.SIZES_PT["A4"])
        self.assertEqual(len(ours), len(layout))
        table = inkchart.gen.load()
        for got, patch in zip(ours, layout):
            want = inkchart.ink_for(inkchart.rgb8(patch["rgb"]), *table)
            for plane, ink in zip("CMYK", want):
                self.assertLessEqual(abs(got["planes"][plane] - ink) * 255, 1.5,
                                     f"{got['label']} {plane}: "
                                     f"{got['planes'][plane]:.3f} vs {ink:.3f}")


class TestRequestMap(unittest.TestCase):
    def test_borderless_suffix(self):
        self.assertIn("borderless=true", request_for({"case": "x", "options": {"pt": "BrA4_B"}}))
        self.assertIn("borderless=false", request_for({"case": "x", "options": {"pt": "BrPhotoL_S"}}))

    def test_skips(self):
        for n in ("cm-none", "ce-on", "dither", "sd-on", "q-plainfast", "jpeg-x", "duplex-long-d1"):
            self.assertIsNone(request_for({"case": n, "options": {"pt": "A4"}}))

    def test_thick_and_duplex(self):
        o = request_for({"case": "x", "options": {"pt": "A4", "thick": "Thick"}})
        self.assertIn("media-type=stationery-heavyweight", o)
        o = request_for({"case": "x", "options": {"pt": "A4", "md": "PlainDuplex",
                                                   "duplex": "DuplexTumble"}})
        self.assertIn("sides=two-sided-short-edge", o)
        self.assertIn("media-type=stationery", o)


if __name__ == "__main__":
    unittest.main(verbosity=2)
