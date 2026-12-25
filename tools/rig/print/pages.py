#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generate synthetic PostScript test pages for the HBP capture matrix.

usage: pages.py <name> <out.ps> [--size WxH_pt]
       pages.py --list

All pages are written by us; nothing here comes from Brother.
"""
import colorsys
import sys

SIZES_PT = {
    "A4": (595, 842), "Letter": (612, 792), "A5": (420, 595), "A6": (298, 420),
    "4x6": (288, 432), "DL": (312, 624),
    # Gap sizes (PostScript points, matching the device's media sizes).
    "Executive": (522, 756), "5x8": (360, 576), "PhotoL": (252, 360), "5x7": (359, 505),
    "Env10": (297, 684), "Monarch": (279, 540), "C5": (459, 649),
}

TOP_MARGIN_PT = 9        # bordered top margin (300/10000 in ~ 3 mm ~ 9 pt)

MM = 72 / 25.4


def _doc(pages, w, h):
    out = ["%!PS-Adobe-3.0", f"%%BoundingBox: 0 0 {w} {h}", f"%%Pages: {len(pages)}",
           "%%EndComments",
           f"<< /PageSize [{w} {h}] >> setpagedevice"]
    for i, body in enumerate(pages, 1):
        out += [f"%%Page: {i} {i}", "gsave", body, "grestore", "showpage"]
    out.append("%%EOF")
    return "\n".join(out) + "\n"


def white(w, h):
    return [""]


def k100(w, h):
    # DeviceGray black reaches Brother's filter as RGB (0,0,0) -> pure K.
    # (0 0 0 1 setcmykcolor becomes rich black through Ghostscript's ICC path.)
    return [f"0 setgray 0 0 {w} {h} rectfill"]


def cmyk_patches(w, h):
    s = 120
    cells = [("1 0 0 0", 60, h - 60 - s), ("0 1 0 0", 60 + s + 40, h - 60 - s),
             ("0 0 1 0", 60, h - 60 - 2 * s - 40), ("0 0 0 1", 60 + s + 40, h - 60 - 2 * s - 40)]
    return ["\n".join(f"{c} setcmykcolor {x} {y} {s} {s} rectfill" for c, x, y in cells)]


def grey_ramp(w, h):
    n, x0, bw, bh = 21, 30, (w - 60) / 21, 150
    return ["\n".join(f"{1 - i / 20:.3f} setgray {x0 + i * bw:.2f} {h / 2:.0f} {bw:.2f} {bh} rectfill"
                      for i in range(n))]


def rgb_ramp(w, h):
    rows = []
    for r, (cr, cg, cb) in enumerate([(1, 0, 0), (0, 1, 0), (0, 0, 1)]):
        for i in range(32):
            t = i / 31
            rows.append(f"{cr * t:.3f} {cg * t:.3f} {cb * t:.3f} setrgbcolor "
                        f"{30 + i * (w - 60) / 32:.2f} {h - 150 - r * 120} {(w - 60) / 32:.2f} 100 rectfill")
    return ["\n".join(rows)]


def text_10pt(w, h):
    lines = ["/Helvetica findfont 10 scalefont setfont 0 setgray"]
    y = h - 60
    i = 0
    while y > 60:
        lines.append(f"50 {y} moveto (Line {i:03d}: The quick brown fox jumps over the lazy dog 0123456789) show")
        y -= 13
        i += 1
    return ["\n".join(lines)]


def photo_like(w, h):
    # Smooth gradients via shfill (axial + radial), no Brother data.
    return [f"""<< /ShadingType 2 /ColorSpace /DeviceRGB /Coords [0 0 {w} {h}]
 /Function << /FunctionType 2 /Domain [0 1] /C0 [0.9 0.3 0.1] /C1 [0.1 0.4 0.9] /N 1 >> /Extend [true true] >> shfill
<< /ShadingType 3 /ColorSpace /DeviceRGB /Coords [{w / 2} {h / 2} 0 {w / 2} {h / 2} {w / 3}]
 /Function << /FunctionType 2 /Domain [0 1] /C0 [1 1 0.8] /C1 [0.2 0.6 0.2] /N 1 >> /Extend [false false] >> shfill"""]


def duplex_4p(w, h):
    pages = []
    for n in range(1, 5):
        pages.append(f"""/Helvetica-Bold findfont 200 scalefont setfont 0 setgray
{w / 2 - 60} {h / 2 - 70} moveto ({n}) show
newpath {w / 2} {h - 60} moveto {w / 2 - 50} {h - 140} lineto {w / 2 + 50} {h - 140} lineto closepath fill
{w / 2 - 12} {h - 260} 24 120 rectfill""")
    return pages


def edge_marks(w, h):
    out = ["0 setgray 0.5 setlinewidth"]
    for d in (0, 3, 5):
        o = d * MM
        L = 20
        out += [f"newpath {o} {h / 2 - L} moveto {o} {h / 2 + L} lineto stroke",
                f"newpath {w - o} {h / 2 - L} moveto {w - o} {h / 2 + L} lineto stroke",
                f"newpath {w / 2 - L} {o} moveto {w / 2 + L} {o} lineto stroke",
                f"newpath {w / 2 - L} {h - o} moveto {w / 2 + L} {h - o} lineto stroke"]
    out.append(f"0 0 0 1 setcmykcolor 0 0 15 15 rectfill {w - 15} {h - 15} 15 15 rectfill")
    return ["\n".join(out)]


def _square_at(inches):
    """1-inch solid K square, 1 in from the left, `inches` below the top margin."""
    def page(w, h):
        top = h - TOP_MARGIN_PT - inches * 72
        return [f"0 setgray 72 {top - 72} 72 72 rectfill"]
    return page


def exit_chart(w, h):
    """Native-vs-printer exit chart (docs/acceptance/printing.md): photo-like gradients on the top
    60 % and the 21-step grey ramp below, on one sheet."""
    n, x0, bw = 21, 30, (w - 60) / 21
    ramp = "\n".join(f"{1 - i / 20:.3f} setgray {x0 + i * bw:.2f} 60 {bw:.2f} 150 rectfill"
                     for i in range(n))
    return [f"gsave 0 {h * 0.4:.0f} {w} {h * 0.6:.0f} rectclip\n{photo_like(w, h)[0]}\ngrestore\n{ramp}"]


CALIBRATION_HUES = [("R", 0), ("Y", 60), ("G", 120), ("C", 180), ("B", 240), ("M", 300)]
CALIBRATION_SATS = (0.05, 0.1, 0.25, 0.5, 0.75, 1.0)
CALIBRATION_VALS = (0.3, 0.6, 1.0)
CALIBRATION_DARK_VALS = (0.1, 0.2)


def _calibration_positions(w, h, colours):
    cols = 9
    rows = (len(colours) + cols - 1) // cols
    cell_w = (w - 60) / cols
    cell_h = (h - 64) / rows
    patch = min(40.0, cell_w - 6, cell_h - 12)
    out = []
    for i, rgb in enumerate(colours):
        col, row = i % cols, i // cols
        x = 30 + col * cell_w + (cell_w - patch) / 2
        y = h - 40 - row * cell_h - patch
        label = f"{i:03d} #%02X%02X%02X" % tuple(round(c * 255) for c in rgb)
        out.append({"index": i, "rgb": rgb, "label": label,
                    "x": x, "y": y, "w": patch, "h": patch})
    return out


def calibration_layout(w, h):
    """Positions for the calibration patches, shared with the offline measurer.

    Eleven neutral steps plus a 6-hue sweep over six saturation and three
    value levels. Each entry carries the sRGB value, its printed label and
    the patch rectangle in PostScript points (origin bottom-left)."""
    colours = [(i / 10,) * 3 for i in range(11)]
    for _name, hue in CALIBRATION_HUES:
        for sat in CALIBRATION_SATS:
            for val in CALIBRATION_VALS:
                colours.append(colorsys.hsv_to_rgb(hue / 360.0, sat, val))
    return _calibration_positions(w, h, colours)


def calibration_dark_layout(w, h):
    """Dark end of the hue/saturation sweep (values 0.1 and 0.2)."""
    colours = []
    for _name, hue in CALIBRATION_HUES:
        for sat in CALIBRATION_SATS:
            for val in CALIBRATION_DARK_VALS:
                colours.append(colorsys.hsv_to_rgb(hue / 360.0, sat, val))
    return _calibration_positions(w, h, colours)


# The printer's own rendering has more contrast and chroma than Brother's
# Linux filter output (scanned exit charts: printer lighter above mid-grey,
# darker below it, ~20 % more chroma). Measurement pages print this contrast-expanded
# colour; the table built from them is indexed by the ORIGINAL colour, so the
# conversion applies the same pre-compensation without touching neutrals'
# hue or the media ink limits.
CALIBRATION_CONTRAST = 1.18


def _with_contrast(patches):
    def scale(v):
        x = 128.0 + (round(v * 255.0) - 128.0) * CALIBRATION_CONTRAST
        return min(255.0, max(0.0, x)) / 255.0

    out = []
    for p in patches:
        q = dict(p)
        q["print_rgb"] = tuple(scale(c) for c in p["rgb"])
        out.append(q)
    return out


def calibration_precomp_layout(w, h):
    return _with_contrast(calibration_layout(w, h))


def calibration_dark_precomp_layout(w, h):
    return _with_contrast(calibration_dark_layout(w, h))


def _calibration_body(w, h, title, patches):
    lines = ["/Helvetica-Bold findfont 12 scalefont setfont",
             f"30 {h - 24} moveto ({title}) show",
             "/Helvetica findfont 5 scalefont setfont",
             f"30 {h - 36} moveto (Each swatch is labelled with its 8-bit sRGB hex value.) show"]
    for p in patches:
        r, g, b = p.get("print_rgb", p["rgb"])
        lines.append(f"{r:.3f} {g:.3f} {b:.3f} setrgbcolor "
                     f"{p['x']:.2f} {p['y']:.2f} {p['w']:.2f} {p['h']:.2f} rectfill")
    lines += ["0 setgray", "/Helvetica findfont 4.5 scalefont setfont"]
    for p in patches:
        width = 2.25 * len(p["label"])
        lines.append(f"{p['x'] + (p['w'] - width) / 2:.2f} {p['y'] - 6:.2f} moveto ({p['label']}) show")
    return ["\n".join(lines)]


def calibration_patches(w, h):
    """Labelled sRGB patches for offline colour fitting: owned data only."""
    return _calibration_body(w, h, "Calibration patches - sRGB, 300 dpi",
                             calibration_layout(w, h))


def calibration_dark(w, h):
    """Dark chromatic patches so shadows do not extrapolate from value 0.3."""
    return _calibration_body(w, h, "Calibration patches (dark) - sRGB, 300 dpi",
                             calibration_dark_layout(w, h))


def calibration_precomp(w, h):
    """Measurement page: prints the contrast-expanded colours for the fit."""
    return _calibration_body(w, h, "Calibration patches (pre-compensated) - sRGB, 300 dpi",
                             calibration_precomp_layout(w, h))


def calibration_dark_precomp(w, h):
    return _calibration_body(w, h, "Calibration patches (dark, pre-compensated) - sRGB, 300 dpi",
                             calibration_dark_precomp_layout(w, h))


# Registration marks for pages that are printed and scanned back (scanread.py).
# Squares in the corners fix position, skew and scale; the extra one halfway
# down the left edge tells which way up the sheet lay on the glass.
MARK_PT = 10
MARK_EDGE_PT = 14


def scan_marks(w, h):
    """(corners TL, TR, BL, BR; orientation mark), as centres in points from
    the bottom left."""
    e = MARK_EDGE_PT + MARK_PT / 2
    return [(e, h - e), (w - e, h - e), (e, e), (w - e, e)], (e, h / 2)


def _scan_page(title, layout):
    def page(w, h):
        corners, orient = scan_marks(w, h)
        marks = "\n".join(f"{x - MARK_PT / 2:.2f} {y - MARK_PT / 2:.2f} {MARK_PT} {MARK_PT} rectfill"
                          for x, y in corners + [orient])
        # Exact 8-bit colours, so Ghostscript's rounding can't pick another one.
        patches = [dict(p, print_rgb=tuple(round(c * 255) / 255 for c in p["rgb"]))
                   for p in layout(w, h)]
        return [_calibration_body(w, h, title, patches)[0] + "\n0 setgray\n" + marks]
    return page


# Ink chart: 83 known ink mixtures. Each is printed by a build whose colour
# table maps that patch's sRGB "address" to the mixture (inkchart.py). Only
# table points that 8-bit sRGB hits closely are used as addresses.
INK_SATS = (0.25, 0.5, 0.75, 1.0)


def ink_layout(w, h):
    colours = [(i / 10,) * 3 for i in range(11)]
    for _name, hue in CALIBRATION_HUES:
        for sat in INK_SATS:
            for val in CALIBRATION_VALS:
                colours.append(colorsys.hsv_to_rgb(hue / 360.0, sat, val))
    return _calibration_positions(w, h, colours)


SCAN_LAYOUTS = {"scan-patches": calibration_layout, "scan-dark": calibration_dark_layout,
                "scan-ink": ink_layout}

PAGES = {"white": white, "k100": k100, "cmyk-patches": cmyk_patches, "grey-ramp": grey_ramp,
         "rgb-ramp": rgb_ramp, "text-10pt": text_10pt, "photo-like": photo_like,
         "duplex-4p": duplex_4p, "edge-marks": edge_marks,
         "square-0in": _square_at(0), "square-1in": _square_at(1), "square-2in": _square_at(2),
         "exit-chart": exit_chart, "calibration-patches": calibration_patches,
         "calibration-dark": calibration_dark,
         "calibration-precomp": calibration_precomp,
         "calibration-dark-precomp": calibration_dark_precomp,
         **{name: _scan_page(name, layout) for name, layout in SCAN_LAYOUTS.items()}}


def main(argv):
    if argv[1:2] == ["--list"]:
        print("\n".join(PAGES))
        return 0
    if len(argv) < 3 or argv[1] not in PAGES:
        print(__doc__, file=sys.stderr)
        return 2
    size = "A4"
    if "--size" in argv:
        size = argv[argv.index("--size") + 1]
    w, h = SIZES_PT[size]
    with open(argv[2], "w") as f:
        f.write(_doc(PAGES[argv[1]](w, h), w, h))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
