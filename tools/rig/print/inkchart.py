#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Colour table for printing the scan-ink page at known ink amounts.

usage: inkchart.py <table.h> <inks.json>

Writes a stand-in for libbrj/color_calibration.h that maps each scan-ink
patch to one ink mixture (build it with build-candidate.sh), and the ink each
patch really gets, as fractions of the top drop level. Every mixture stays
within the plain-media ink limits (docs/protocol/hbp.md 7.6).
"""
import colorsys
import importlib.util
import json
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import pages  # noqa: E402

_spec = importlib.util.spec_from_file_location(
    "gen_color_table", os.path.join(HERE, "gen-color-table.py"))
gen = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(gen)

LIMITS = [gen.INK[p] for p in gen.PLANES]
TOTAL = 1.50
SATS = pages.CALIBRATION_SATS
VALS = gen.VALS


def mixtures():
    """83 C,M,Y,K mixtures (1 = the plane's limit). The first is solid K, for
    text and marks; number 10 is bare paper, the page background's address."""
    out = []
    for plane in range(4):
        for v in (0.1, 0.2, 0.35, 0.5, 0.7, 1.0):
            out.append([v if i == plane else 0.0 for i in range(4)])
    pairs = [(0, 1), (0, 2), (1, 2)]
    for a, b in pairs:
        for va in (0.3, 0.65, 1.0):
            for vb in (0.3, 0.65, 1.0):
                out.append([va if i == a else vb if i == b else 0.0 for i in range(4)])
    out += [[v, v, v, 0.0] for v in (0.15, 0.3, 0.5, 0.7)]
    out += [[v, v, v, k] for v, ks in ((0.3, (0.2, 0.45, 0.65)), (0.5, (0.15, 0.3, 0.45)))
            for k in ks]
    for plane in range(3):
        for v in (0.4, 0.8):
            for k in (0.3, 0.6):
                out.append([v if i == plane else k if i == 3 else 0.0 for i in range(4)])
    for pair in pairs:
        for k in (0.25, 0.5, 0.7):
            out.append([0.6 if i in pair else k if i == 3 else 0.0 for i in range(4)])
    solid_k = out.index([0.0, 0.0, 0.0, 1.0])
    out.insert(0, out.pop(solid_k))
    out.insert(10, [0.0] * 4)
    return out


def tables(mix):
    """Neutral and chroma tables with mixture i at scan-ink patch i's address.
    Points no patch uses copy a neighbour, so 8-bit rounding barely matters."""
    neutral = [list(m) for m in mix[:11]]
    chroma = [[[None] * len(VALS) for _ in SATS] for _ in range(gen.HUES)]
    it = iter(mix[11:])
    for h in range(gen.HUES):
        for s in range(2, len(SATS)):
            for v in range(2, len(VALS)):
                chroma[h][s][v] = list(next(it))
        for s in range(len(SATS)):
            for v in range(len(VALS)):
                chroma[h][s][v] = chroma[h][max(s, 2)][max(v, 2)]
    return neutral, chroma


def _bracket(knots, x):
    if x <= knots[0]:
        return 0, 0.0
    if x >= knots[-1]:
        return len(knots) - 1, 0.0
    i = max(j for j, k in enumerate(knots) if k <= x)
    return i, (x - knots[i]) / (knots[i + 1] - knots[i])


def weights(rgb8):
    """How libbrj/color.c mixes table points for an 8-bit sRGB colour:
    {("n", step) or ("c", hue, sat, val): weight}."""
    h, _, _ = colorsys.rgb_to_hsv(*(c / 255 for c in rgb8))
    mx, mn = max(rgb8), min(rgb8)
    val = mx / 255
    sat = (mx - mn) / mx if mx else 0.0
    out = {}

    def add(key, w):
        if w:
            out[key] = out.get(key, 0.0) + w

    chromatic = min(1.0, sat / SATS[0])
    if chromatic < 1.0:
        n = min(9, int(val * 10 + 1e-6))
        t = val * 10 - n
        add(("n", n), (1 - chromatic) * (1 - t))
        add(("n", n + 1), (1 - chromatic) * t)
    if chromatic > 0.0:
        dark = min(1.0, val / VALS[0])
        add(("n", 0), chromatic * (1 - dark))
        x = h * 6
        hi = int(x + 1e-9) % 6
        ht = max(0.0, x - int(x + 1e-9))
        si, st = _bracket(SATS, sat)
        vi, vt = _bracket(VALS, val)
        for hh, hw in ((hi, 1 - ht), ((hi + 1) % 6, ht)):
            for ss, sw in ((si, 1 - st), (si + 1, st)):
                for vv, vw in ((vi, 1 - vt), (vi + 1, vt)):
                    add(("c", hh, ss, vv), chromatic * dark * hw * sw * vw)
    return out


def ink_for(rgb8, neutral, chroma):
    """Ink per plane after the media limits, as fractions of the top level."""
    v = [0.0] * 4
    for key, w in weights(rgb8).items():
        row = neutral[key[1]] if key[0] == "n" else chroma[key[1]][key[2]][key[3]]
        for i in range(4):
            v[i] += w * row[i]
    v = [a * b for a, b in zip(v, LIMITS)]
    scale = min(1.0, TOTAL / sum(v)) if sum(v) else 1.0
    return [a * scale for a in v]


def rgb8(rgb):
    """The 8-bit colour the scan-* pages print for a patch."""
    return tuple(round(c * 255) for c in rgb)


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    neutral, chroma = tables(mixtures())
    with open(argv[1], "w") as f:
        f.write(gen.render(neutral, chroma))
    inks = [{"index": p["index"], "planes": [round(v, 4) for v in
                                              ink_for(rgb8(p["rgb"]), neutral, chroma)]}
            for p in pages.ink_layout(*pages.SIZES_PT["A4"])]
    with open(argv[2], "w") as f:
        json.dump(inks, f, indent=1)
        f.write("\n")
    print(f"{len(inks)} ink patches -> {argv[1]}, {argv[2]}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
