#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read the patches of a printed and scanned scan-* page.

usage: scanread.py <scan.png> <layout> <out.json> [--dpi 600] [--mask X,Y,W,H]

<layout> is scan-patches, scan-dark or scan-ink. Finds the corner marks,
corrects shift, skew, scale and an upside-down sheet, and averages each patch
interior in linear light, relative to the sheet's own bare paper. Colours are
the scanner's, not absolute: compare only sheets scanned with equal settings.
Scan at 600 dpi: at 300 the scanner's one-colour-at-a-time lines beat with the
print's 300 dpi rows and tint even pure black ink. --mask leaves out a
rectangle of the scan (mm from its top left), for a scratch on the glass.
Needs numpy and Pillow.
"""
import argparse
import json
import os
import sys

import numpy as np
from PIL import Image

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pages  # noqa: E402

SEARCH_MM = 22          # how far from its nominal place a mark may lie
MAX_RESIDUAL_PT = 1.0   # marks off a common affine fit by more: misread
MIN_CONTRAST = 0.35     # mark against its surround, 0..1


class ScanError(Exception):
    pass


def to_linear(srgb):
    s = np.asarray(srgb, float)
    return np.where(s <= 0.04045, s / 12.92, ((s + 0.055) / 1.055) ** 2.4)


def to_lab(linear):
    """CIELAB (D65) of linear sRGB relative to paper white."""
    m = np.array([[0.4124564, 0.3575761, 0.1804375],
                  [0.2126729, 0.7151522, 0.0721750],
                  [0.0193339, 0.1191920, 0.9503041]])
    t = np.asarray(linear, float) @ m.T / m.sum(axis=1)
    f = np.where(t > 216 / 24389, np.cbrt(np.maximum(t, 0)), (24389 / 27 * t + 16) / 116)
    return np.stack([116 * f[..., 1] - 16, 500 * (f[..., 0] - f[..., 1]),
                     200 * (f[..., 1] - f[..., 2])], axis=-1)


def delta_e(a, b):
    """CIEDE2000 between Lab arrays."""
    a, b = np.asarray(a, float), np.asarray(b, float)
    L1, a1, b1 = np.moveaxis(a, -1, 0)
    L2, a2, b2 = np.moveaxis(b, -1, 0)
    cm7 = ((np.hypot(a1, b1) + np.hypot(a2, b2)) / 2) ** 7
    g = 0.5 * (1 - np.sqrt(cm7 / (cm7 + 25.0 ** 7)))
    a1, a2 = a1 * (1 + g), a2 * (1 + g)
    c1, c2 = np.hypot(a1, b1), np.hypot(a2, b2)
    h1 = np.degrees(np.arctan2(b1, a1)) % 360
    h2 = np.degrees(np.arctan2(b2, a2)) % 360
    grey = c1 * c2 == 0
    dh = np.where(grey, 0, (h2 - h1 + 180) % 360 - 180)
    dH = 2 * np.sqrt(c1 * c2) * np.sin(np.radians(dh / 2))
    hs = h1 + h2
    hm = np.where(grey, hs, np.where(np.abs(h1 - h2) <= 180, hs / 2,
                                     np.where(hs < 360, hs / 2 + 180, hs / 2 - 180)))
    Lm, cm = (L1 + L2) / 2, (c1 + c2) / 2
    t = (1 - 0.17 * np.cos(np.radians(hm - 30)) + 0.24 * np.cos(np.radians(2 * hm))
         + 0.32 * np.cos(np.radians(3 * hm + 6)) - 0.20 * np.cos(np.radians(4 * hm - 63)))
    sl = 1 + 0.015 * (Lm - 50) ** 2 / np.sqrt(20 + (Lm - 50) ** 2)
    sc, sh = 1 + 0.045 * cm, 1 + 0.015 * cm * t
    rt = (-2 * np.sqrt(cm ** 7 / (cm ** 7 + 25.0 ** 7))
          * np.sin(np.radians(60 * np.exp(-(((hm - 275) / 25) ** 2)))))
    x, y, z = (L2 - L1) / sl, (c2 - c1) / sc, dH / sh
    return np.sqrt(np.maximum(0, x * x + y * y + z * z + rt * y * z))


def _box_mean(cum, y, x, n):
    return (cum[y + n, x + n] - cum[y, x + n] - cum[y + n, x] + cum[y, x]) / (n * n)


def find_mark(grey, cx, cy, side, reach):
    """Centre (x, y) of the dark square of `side` px nearest the description:
    dark inside, bare paper around, within `reach` px of (cx, cy)."""
    ring = max(3, int(side * 0.4))
    gap = max(1, int(side * 0.12))
    outer = int(side) + 2 * (ring + gap)
    # A mark may lie right at the scan's edge: continue the paper past it.
    pad = ring + gap
    grey = np.pad(grey, pad, constant_values=float(np.median(grey)))
    cx, cy = cx + pad, cy + pad
    x0, y0 = max(0, int(cx - reach)), max(0, int(cy - reach))
    win = grey[y0:int(cy + reach), x0:int(cx + reach)]
    if min(win.shape) <= outer:
        raise ScanError("the scan is too small for the corner marks")
    cum = np.pad(win, ((1, 0), (1, 0))).cumsum(0).cumsum(1)
    ys, xs = np.mgrid[0:win.shape[0] - outer, 0:win.shape[1] - outer]
    inner = int(side * 0.8)
    off = (outer - inner) // 2
    dark = _box_mean(cum, ys + off, xs + off, inner)
    # Least bright of the four sides, so edges of larger shapes score badly.
    def strip(yy, xx, hh, ww):
        return (cum[yy + hh, xx + ww] - cum[yy, xx + ww] - cum[yy + hh, xx] + cum[yy, xx]) / (hh * ww)
    sides = np.minimum.reduce([strip(ys, xs, ring, outer), strip(ys + outer - ring, xs, ring, outer),
                               strip(ys, xs, outer, ring), strip(ys, xs + outer - ring, outer, ring)])
    score = sides - dark
    y, x = np.unravel_index(np.argmax(score), score.shape)
    if score[y, x] < MIN_CONTRAST:
        raise ScanError(f"no corner mark near pixel ({cx - pad:.0f}, {cy - pad:.0f})")
    cut = win[y:y + outer, x:x + outer]
    w = np.clip(sides[y, x] - 0.15 - cut, 0, None)
    gy, gx = np.mgrid[0:outer, 0:outer]
    return (x0 + x - pad + (w * gx).sum() / w.sum() + 0.5,
            y0 + y - pad + (w * gy).sum() / w.sum() + 0.5)


def register(grey, dpi):
    """2x3 matrix from page points (origin bottom left) to scan pixels, and the
    largest mark residual in points."""
    w, h = pages.SIZES_PT["A4"]
    s = dpi / 72
    corners, orient = pages.scan_marks(w, h)
    found = [find_mark(grey, x * s, (h - y) * s, pages.MARK_PT * s, SEARCH_MM * dpi / 25.4)
             for x, y in corners]

    def fit(pts):
        a = np.array([[x, y, 1] for x, y in corners])
        m, *_ = np.linalg.lstsq(a, np.array(pts), rcond=None)
        return m.T, np.abs(a @ m - pts).max() / s

    def level(m, x, y):
        px, py = m @ (x, y, 1)
        r = int(pages.MARK_PT * s * 0.3)
        return grey[int(py) - r:int(py) + r + 1, int(px) - r:int(px) + r + 1].mean()

    m, residual = fit(found)
    here, across = level(m, *orient), level(m, w - orient[0], orient[1])
    if abs(here - across) < MIN_CONTRAST:
        raise ScanError("can't tell which way up the sheet is")
    if across < here:
        m, residual = fit(found[::-1])
    if residual > MAX_RESIDUAL_PT:
        raise ScanError(f"corner marks disagree by {residual:.2f} pt")
    return m, residual


def _region(img, m, x, y, w, h, mask=None):
    """Pixels whose centres fall in a page rectangle but not in the mask
    (x0, y0, x1, y1 in scan pixels)."""
    c = np.array([m @ (px, py, 1) for px in (x, x + w) for py in (y, y + h)])
    x0, y0 = np.floor(c.min(0)).astype(int)
    x1, y1 = np.ceil(c.max(0)).astype(int)
    if x0 < 0 or y0 < 0 or x1 > img.shape[1] or y1 > img.shape[0]:
        raise ScanError("part of the page is outside the scan")
    gy, gx = np.mgrid[y0:y1, x0:x1]
    inv = np.linalg.inv(m[:, :2])
    p = (np.stack([gx + 0.5, gy + 0.5], -1) - m[:, 2]) @ inv.T
    keep = (p[..., 0] >= x) & (p[..., 0] <= x + w) & (p[..., 1] >= y) & (p[..., 1] <= y + h)
    if mask:
        keep &= ~((gx >= mask[0]) & (gx < mask[2]) & (gy >= mask[1]) & (gy < mask[3]))
    return img[y0:y1, x0:x1][keep]


def read(image, layout, dpi=600, inset=0.2, mask_mm=None):
    rgb = np.asarray(image.convert("RGB"), dtype=np.uint8)
    mask = None
    if mask_mm:
        x, y, mw, mh = (v * dpi / 25.4 for v in mask_mm)
        mask = (x, y, x + mw, y + mh)
    m, residual = register(rgb.mean(axis=2) / 255, dpi)
    w, h = pages.SIZES_PT["A4"]
    patches = pages.SCAN_LAYOUTS[layout](w, h)
    # Bare paper: the strips between the edge marks and the patch grid.
    paper = to_linear(np.concatenate([_region(rgb, m, x, y, 8, 60)
                                      for x in (18, w - 26)
                                      for y in (h * 0.2, h * 0.7)]) / 255)
    white = np.median(paper, axis=0)
    out = []
    for p in patches:
        box = (p["x"] + p["w"] * inset, p["y"] + p["h"] * inset,
               p["w"] * (1 - 2 * inset), p["h"] * (1 - 2 * inset))
        raw = _region(rgb, m, *box, mask=mask)
        value = to_linear(raw / 255).mean(axis=0) / white
        out.append({"index": p["index"], "label": p["label"],
                    "linear": [round(float(v), 5) for v in value],
                    "lab": [round(float(v), 2) for v in to_lab(value)],
                    "clipped": round(float(((raw == 0) | (raw == 255)).any(axis=1).mean()), 3)})
    return {"layout": layout, "dpi": dpi, "residual_pt": round(float(residual), 3),
            "paper_linear": [round(float(v), 5) for v in white], "patches": out}


def main(argv):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("scan")
    ap.add_argument("layout", choices=sorted(pages.SCAN_LAYOUTS))
    ap.add_argument("out")
    ap.add_argument("--dpi", type=int, default=600)
    ap.add_argument("--mask", type=lambda v: tuple(float(x) for x in v.split(",")))
    args = ap.parse_args(argv[1:])
    try:
        result = read(Image.open(args.scan), args.layout, args.dpi, mask_mm=args.mask)
    except ScanError as error:
        raise SystemExit(f"{args.scan}: {error}") from None
    result["source"] = os.path.basename(args.scan)
    with open(args.out, "w") as f:
        json.dump(result, f, indent=1)
        f.write("\n")
    clipped = sum(p["clipped"] > 0.05 for p in result["patches"])
    print(f"{len(result['patches'])} patches, marks within {result['residual_pt']} pt, "
          f"{clipped} with clipped pixels -> {args.out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
