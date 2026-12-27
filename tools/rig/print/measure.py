#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Sample ink coverage from an HBP stream of a calibration page.

usage: measure.py <capture.hbp> <out.json> [--layout calibration|calibration-dark|solids]
                  [--media stationery] [--size A4] [--inset 0.2]

The stream is Brother's filter output from tools/rig/print/run-filter.sh, or
ours (`brj hbp`), whose printable area is the Windows driver's.
Decoded plain-mode rows carry drop levels 0..4 per plane; the mean level
inside a patch interior divided by 4 is the reference ink fraction that
libbrj's RGB→CMYK conversion is fitted against. Coordinates follow the
A4 plain bordered layouts in docs/protocol/hbp.md §7.1: raster pixel (0, 0)
sits L, T px (600 dpi) from the page's left and top edges, 75, 74 in the
filter's streams and 68, 68 in ours, and raster row 0 at feed Y0=16720
(1/24000 in). Stdlib only.
"""
import argparse
import json
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pages  # noqa: E402

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                "..", ".."))
import hbpdump  # noqa: E402

PLANES = ("C", "M", "Y", "K")
A4_BORDERED = {"W600": 4808, "H600": 6868, "L600": 75, "T600": 74,
               "Y0": 16720, "rows_per_pass": 209}
# The same in a stream of ours; W600 includes the 4 pixels that fill a byte.
A4_WINDOWS = dict(A4_BORDERED, W600=4824, H600=6876, L600=68, T600=68)
LAYOUTS = {(63, 74, 70, 11): A4_BORDERED, (68, 68, 68, 72): A4_WINDOWS}
PIXELS_PER_INCH = 600
PT_PER_INCH = 72
FEED_PER_PIXEL600 = 40
TOP_LEVEL = 4.0


def x_pixel(page_x_pt, spec=A4_BORDERED):
    """600-dpi raster pixel column for a point measured from the page's left."""
    return page_x_pt * PIXELS_PER_INCH / PT_PER_INCH - spec["L600"]


def feed_at(page_y_pt, page_h_pt, spec=A4_BORDERED):
    """Feed position (1/24000 in) for a point `page_y_pt` above the page bottom."""
    top_px = (page_h_pt - page_y_pt) * PIXELS_PER_INCH / PT_PER_INCH
    return spec["Y0"] + FEED_PER_PIXEL600 * (top_px - spec["T600"])


def nibble(row, x):
    """Drop level at pixel x of a plain-mode 4-bpp row (high nibble first)."""
    b = row[x >> 1]
    return (b >> 4) if (x & 1) == 0 else (b & 0x0F)


def sample(page, x0, x1, feed_top, feed_bottom, planes=PLANES, expected_width=None):
    """Mean level/top-level per plane over a rectangle of the decoded page.

    Every nozzle row in range contributes, including blank rows (no Z/G
    entry), so empty space counts as zero ink rather than being skipped."""
    sums = dict.fromkeys(planes, 0)
    counts = dict.fromkeys(planes, 0)
    y = 0
    for ps in page["passes"]:
        y += ps["feed_before"]
        filled = dict(ps["rows"])
        for slot in range(ps["slots"]):
            row_y = y + hbpdump.ROW_PITCH_UNITS * (slot // len(planes))
            if not feed_top <= row_y <= feed_bottom:
                continue
            plane = planes[slot % len(planes)]
            payload = filled.get(slot)
            if payload is None:
                counts[plane] += max(0, x1 - x0)
                continue
            row = hbpdump.unpack_row(payload)
            width = len(row) * hbpdump.pixels_per_byte(page)
            if expected_width is not None and width != expected_width:
                raise hbpdump.HbpError(f"decoded row is {width} pixels, expected {expected_width}")
            if not 0 <= x0 < x1 <= width:
                raise hbpdump.HbpError(f"sample box [{x0}, {x1}) exceeds row width {width}")
            for x in range(x0, x1):
                sums[plane] += nibble(row, x)
                counts[plane] += 1
    return {pl: (sums[pl] / counts[pl] / TOP_LEVEL if counts[pl] else None)
            for pl in planes}


def sample_box(patch, page_h_pt, spec=A4_BORDERED, inset=0.2):
    """(x0, x1, feed_top, feed_bottom) for a patch's interior."""
    x0 = x_pixel(patch["x"] + patch["w"] * inset, spec)
    x1 = x_pixel(patch["x"] + patch["w"] * (1.0 - inset), spec)
    top_pt = patch["y"] + patch["h"] * (1.0 - inset)
    bottom_pt = patch["y"] + patch["h"] * inset
    return (round(x0), round(x1),
            feed_at(top_pt, page_h_pt, spec),
            feed_at(bottom_pt, page_h_pt, spec))


def solid_boxes(w, h):
    """The four 120 pt CMYK squares of the `cmyk-patches` page."""
    s, gap = 120, 40
    specs = [("C", 60, h - 60 - s), ("M", 60 + s + gap, h - 60 - s),
             ("Y", 60, h - 60 - 2 * s - gap), ("K", 60 + s + gap, h - 60 - 2 * s - gap)]
    return [{"plane": plane, "x": x, "y": y, "w": s, "h": s}
            for plane, x, y in specs]


def measure(path, layout="calibration", size="A4", inset=0.2):
    if size != "A4":
        raise SystemExit("only A4 plain bordered calibration coordinates are supported")
    if not 0 <= inset < 0.5:
        raise SystemExit("inset must be at least 0 and less than 0.5")
    with open(path, "rb") as f:
        d = f.read()
    try:
        commands, parsed = hbpdump.parse(d, keep_rows=True)
    except (hbpdump.HbpError, IndexError) as error:
        raise SystemExit(f"{path}: invalid HBP capture: {error}") from None
    if len(parsed) != 1:
        raise SystemExit(f"{path}: expected one page, found {len(parsed)}")
    if not any(command.name == "FF" for command in commands):
        raise SystemExit(f"{path}: incomplete page (missing form feed)")
    page = parsed[0]
    if page["mode"] != "color" or page.get("I") != 0x41:
        raise SystemExit(f"{path}: plain colour expected (I=0x41)")
    header = page["header"] or {}
    spec = LAYOUTS.get(tuple(header.get("margins") or ()))
    if (header.get("size_code") != 1 or spec is None
            or header.get("P") != [128, 1, spec["rows_per_pass"]]):
        raise SystemExit(f"{path}: A4 plain bordered layout expected")
    page_w, page_h = pages.SIZES_PT[size]
    if layout == "solids":
        patches = solid_boxes(page_w, page_h)
    elif layout == "calibration-dark":
        patches = pages.calibration_dark_layout(page_w, page_h)
    else:
        patches = pages.calibration_layout(page_w, page_h)
    out = []
    for p in patches:
        label = p.get("label") or f"solid-{p['plane']}"
        x0, x1, feed_top, feed_bottom = sample_box(p, page_h, spec, inset)
        if not (0 <= x0 < x1 <= spec["W600"] and feed_top <= feed_bottom):
            raise SystemExit(f"{path}: {label}: invalid sample box")
        try:
            means = sample(page, x0, x1, feed_top, feed_bottom,
                           expected_width=spec["W600"])
        except hbpdump.HbpError as error:
            raise SystemExit(f"{path}: {label}: {error}") from None
        if any(v is None or not 0 <= v <= 1 for v in means.values()):
            raise SystemExit(f"{path}: {label}: no valid samples for one or more planes")
        entry = {"planes": {k: round(v, 4) for k, v in means.items()}}
        if "index" in p:
            entry.update({"index": p["index"], "label": label,
                          "rgb": [round(v, 4) for v in p["rgb"]]})
        else:
            entry.update({"plane": p["plane"], "label": label})
        out.append(entry)
    return {"source": os.path.basename(path), "layout": layout, "size": size,
            "inset": inset,
            "page": {k: header.get(k) for k in
                     ("media", "thickness", "margins", "P", "size_code")},
            "patches": out}


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("capture")
    ap.add_argument("out")
    ap.add_argument("--layout", choices=("calibration", "calibration-dark", "solids"),
                    default="calibration")
    ap.add_argument("--media", default="stationery")
    ap.add_argument("--size", choices=("A4",), default="A4")
    ap.add_argument("--inset", type=float, default=0.2)
    args = ap.parse_args(argv[1:])
    result = measure(args.capture, args.layout, args.size, args.inset)
    result["media"] = args.media
    with open(args.out, "w") as f:
        json.dump(result, f, indent=1)
        f.write("\n")
    print(f"{len(result['patches'])} patches -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
