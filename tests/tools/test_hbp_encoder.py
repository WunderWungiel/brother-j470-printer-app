"""Our HBP encoder (`brj hbp`) against Brother's filter captures.

For each manifest case whose options map to an IPP request, the case's
PostScript page is rendered to PWG raster with Ghostscript, encoded with
`$BRJ hbp`, and compared structurally with Brother's capture through
tools/hbpdump.py.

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
# Brother MediaType -> PWG media-type (plan Task 2 table). PlainDuplex is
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

HEADER_FIELDS = ("size_code", "media", "thickness", "margins", "P", "US", "R", "I",
                 "duplex_side", "duplex_mode", "bidir_off")
INK_PAGES = ("edge-marks", "square-0in", "square-1in", "square-2in")

# Our raster comes from Ghostscript, Brother's from its own filter chain.
# Their edges disagree by up to one 600-dpi input line, so positions are
# compared to within two plain-mode device rows and four plain pixels:
# 1/150 in down, 1/150 in across, in either mode.
TOL_Y = 2 * hbpdump.ROW_PITCH_UNITS          # feed units (1/24000 in)
TOL_X_600 = 4                                # 600-dpi pixels


def without_hq_doubling(ours, theirs):
    """Brother's HQ pass list minus its density-doubling passes.

    hbp.md §7.2/§5 Open: over content-dependent stretches (mostly towards
    the page bottom) Brother adds a pass exactly halfway between two
    neighbouring passes, with rows on a 5-unit lattice that is not decoded.
    A stretch can also start half a step before its first regular pass or
    end half a step after its last one. We print those stretches with the
    regular passes only. A Brother pass we don't have is dropped if it is
    such a half-step pass; anything else fails the match.
    Returns (kept, unexplained).
    """
    mine = set(ours)
    extra = [p not in mine for p in theirs]
    kept = [p for p, e in zip(theirs, extra) if not e]

    def half_step(p):
        import bisect
        k = bisect.bisect_left(kept, p)
        a = kept[k - 1] if k > 0 else None            # kept pass before p
        b = kept[k] if k < len(kept) else None        # kept pass after p
        if a is not None and b is not None and 2 * p == a + b:
            return True                               # midpoint
        if a is not None and k > 1 and 2 * (p - a) == a - kept[k - 2]:
            return True                               # trails a stretch
        if b is not None and k + 1 < len(kept) and 2 * (b - p) == kept[k + 1] - b:
            return True                               # leads a stretch
        return False

    bad = [p for p, e in zip(theirs, extra) if e and not half_step(p)]
    return kept, bad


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
        out.append("print-quality=high")
    return out


def _run(cmd):
    r = subprocess.run(cmd, capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} -> {r.returncode}: {r.stderr.strip()}")
    return r


def summaries(path):
    r = _run([sys.executable, "-I", os.path.join(ROOT, "tools", "hbpdump.py"), path, "--summary"])
    return [json.loads(line) for line in r.stdout.splitlines()]


def pass_positions(data):
    """Per page: the absolute position (sum of F) of every pass."""
    _, pages = hbpdump.parse(data)
    out = []
    for page in pages:
        y, pos = 0, []
        for ps in page["passes"]:
            y += ps["feed_before"]
            pos.append(y)
        out.append(pos)
    return out


def ink_bbox(data):
    """Per page: (x0, x1, y0, y1, row_units) of inked pixels, or None for a blank page.

    x in device pixels, y in feed units (1/24000 in): the pass's cumulative
    feed plus the row's nozzle offset. row_units is one device row in feed units.
    """
    _, pages = hbpdump.parse(data, keep_rows=True)
    out = []
    for page in pages:
        planes = len(hbpdump.planes_for(page))
        bpp = hbpdump.bits_per_pixel(page)
        ppb = 8 // bpp
        mask = (1 << bpp) - 1
        hq = page.get("I") == hbpdump.MODE_HQ
        row_units = hbpdump.FEED_UNITS_PER_INCH // (2400 if hq else 300)
        x0 = y0 = None
        x1 = y1 = -1
        y = 0
        for ps in page["passes"]:
            y += ps["feed_before"]
            for slot, payload in ps["rows"]:
                row = hbpdump.unpack_row(payload)
                nz = [i for i, b in enumerate(row) if b]
                if not nz:
                    continue
                first = next(k for k in range(ppb) if (row[nz[0]] >> (8 - bpp * (k + 1))) & mask)
                last = max(k for k in range(ppb) if (row[nz[-1]] >> (8 - bpp * (k + 1))) & mask)
                px0, px1 = nz[0] * ppb + first, nz[-1] * ppb + last
                ry = y + (slot // planes) * hbpdump.ROW_PITCH_UNITS
                x0 = px0 if x0 is None else min(x0, px0)
                x1 = max(x1, px1)
                y0 = ry if y0 is None else min(y0, ry)
                y1 = max(y1, ry)
        out.append(None if x0 is None else (x0, x1, y0, y1, row_units))
    return out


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
            names = [c["case"] for c, _ in cls.cases]
            ours = ex.map(lambda n: summaries(cls.ours[n]), names)
            theirs = ex.map(lambda n: summaries(os.path.join(CAPS, n + ".hbp")), names)
            cls.sum_ours = dict(zip(names, ours))
            cls.sum_theirs = dict(zip(names, theirs))

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.tmp, ignore_errors=True)

    def test_mapped_cases(self):
        # Guard against the skip list quietly swallowing the matrix.
        self.assertGreaterEqual(len(self.cases), 100)

    def test_headers_match(self):
        for case, opts in self.cases:
            name = case["case"]
            with self.subTest(case=name, opts=opts):
                ours, theirs = self.sum_ours[name], self.sum_theirs[name]
                self.assertEqual(len(ours), len(theirs), "page count")
                for o, t in zip(ours, theirs):
                    self.assertEqual({k: o[k] for k in HEADER_FIELDS},
                                     {k: t[k] for k in HEADER_FIELDS}, f"page {t['page']}")

    def test_pass_geometry_match(self):
        # slots_per_pass is exact; feed_total too, except on a page that ends
        # on its last pass (no final F, hbp.md §7.3), where it is a pass
        # position. Plain pass positions follow the content (§7.2), so each
        # must match Brother's within TOL_Y. HQ passes sit on fixed grids and
        # must match exactly.
        for case, opts in self.cases:
            name = case["case"]
            with self.subTest(case=name, opts=opts):
                with open(self.ours[name], "rb") as f:
                    ours = pass_positions(f.read())
                with open(os.path.join(CAPS, name + ".hbp"), "rb") as f:
                    theirs = pass_positions(f.read())
                for o, t, po, pt in zip(self.sum_ours[name], self.sum_theirs[name], ours, theirs):
                    self.assertEqual(o["slots_per_pass"], t["slots_per_pass"], f"page {t['page']}")
                    if pt and pt[-1] == t["feed_total"]:
                        self.assertEqual(po[-1] if po else None, o["feed_total"],
                                         f"page {t['page']}: Brother ends on its last pass")
                        self.assertLessEqual(abs(o["feed_total"] - t["feed_total"]), TOL_Y)
                    else:
                        self.assertEqual(o["feed_total"], t["feed_total"], f"page {t['page']}")
                for i, (o, t) in enumerate(zip(ours, theirs), 1):
                    if self.sum_theirs[name][i - 1]["I"] == hbpdump.MODE_HQ:
                        t, bad = without_hq_doubling(o, t)
                        self.assertFalse(bad, f"page {i}: Brother passes not explained")
                    self.assertEqual(len(o), len(t), f"page {i} passes: ours {o} Brother {t}")
                    tol = 0 if self.sum_theirs[name][i - 1]["I"] == hbpdump.MODE_HQ else TOL_Y
                    far = [(a, b) for a, b in zip(o, t) if abs(a - b) > tol]
                    self.assertFalse(far, f"page {i} pass positions (ours, Brother)")

    def test_ink_position(self):
        for case, opts in self.cases:
            name = case["case"]
            if case["page"] not in INK_PAGES:
                continue
            with self.subTest(case=name, opts=opts):
                with open(self.ours[name], "rb") as f:
                    ours = ink_bbox(f.read())
                with open(os.path.join(CAPS, name + ".hbp"), "rb") as f:
                    theirs = ink_bbox(f.read())
                self.assertEqual(len(ours), len(theirs), "page count")
                for i, (o, t) in enumerate(zip(ours, theirs), 1):
                    self.assertEqual(o is None, t is None, f"page {i} blank")
                    if t is None:
                        continue
                    dx = TOL_X_600 * (2 if t[4] < hbpdump.ROW_PITCH_UNITS else 1)
                    msg = f"page {i}: ours {o[:4]} Brother {t[:4]}"
                    self.assertLessEqual(abs(o[0] - t[0]), dx, msg)
                    self.assertLessEqual(abs(o[1] - t[1]), dx, msg)
                    self.assertLessEqual(abs(o[2] - t[2]), TOL_Y, msg)
                    self.assertLessEqual(abs(o[3] - t[3]), TOL_Y, msg)

    def test_strict(self):
        for case, _ in self.cases:
            name = case["case"]
            with self.subTest(case=name):
                r = subprocess.run([sys.executable, "-I", os.path.join(ROOT, "tools", "hbpdump.py"),
                                    self.ours[name], "--strict", "--summary"],
                                   capture_output=True, text=True)
                self.assertEqual(r.returncode, 0, r.stderr)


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
    unittest.main()
