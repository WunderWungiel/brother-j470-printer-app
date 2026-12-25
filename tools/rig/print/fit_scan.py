#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Fit the plain-paper colour table to the printer's own rendering.

usage: fit_scan.py            writes docs/calibration/stationery-fit.json
       (then run gen-color-table.py)

docs/calibration/stationery-scan.json holds scans of the same patches printed
by the printer's renderer (the target) and natively at known ink amounts. The
native ones train a model of ink to scanned colour (inkmodel.py); this then
finds the ink at every table point that makes the patches match, starting from
Brother's Linux filter (stationery*.json), within the media's ink limits and
with smooth changes between neighbouring points. Needs numpy.
"""
import json
import os
import sys

import numpy as np

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import inkchart  # noqa: E402
import pages  # noqa: E402
import scanread  # noqa: E402
from inkmodel import InkModel  # noqa: E402

DATA = os.path.join(inkchart.gen.ROOT, "docs", "calibration")
LIMITS = np.array(inkchart.LIMITS)
TOTAL = inkchart.TOTAL
SMOOTH = 4.0                              # weight on uneven change
KEEP = np.array([1.0, 1.0, 1.0, 3.0])     # weight on any change, C M Y K

NODES = ([("n", i) for i in range(11)]
         + [("c", h, s, v) for h in range(6) for s in range(6) for v in range(5)])
INDEX = {k: i for i, k in enumerate(NODES)}
FIXED = [INDEX[("n", 0)], INDEX[("n", 10)]]   # pure black ink; bare paper


def _json(name):
    with open(os.path.join(DATA, name)) as f:
        return json.load(f)


def brother_table():
    """Ink per node measured from Brother's Linux filter."""
    x = np.zeros((len(NODES), 4))
    normal = _json("stationery.json")["patches"]
    dark = _json("stationery-dark.json")["patches"]

    def ink(p):
        return [p["planes"][k] for k in "CMYK"]
    for p in normal[:11]:
        x[INDEX[("n", p["index"])]] = ink(p)
    for p in normal[11:]:
        i = p["index"] - 11
        x[INDEX[("c", i // 18, i // 3 % 6, 2 + i % 3)]] = ink(p)
    for p in dark:
        i = p["index"]
        x[INDEX[("c", i // 12, i // 2 % 6, i % 2)]] = ink(p)
    return np.minimum(x, LIMITS)


def patch_weights():
    """Table points behind each patch: rows are the 119 + 72 patches."""
    w, h = pages.SIZES_PT["A4"]
    patches = pages.calibration_layout(w, h) + pages.calibration_dark_layout(w, h)
    m = np.zeros((len(patches), len(NODES)))
    for row, p in enumerate(patches):
        for key, weight in inkchart.weights(inkchart.rgb8(p["rgb"])).items():
            m[row, INDEX[key]] += weight
    return m


def _roughness():
    rows = []

    def second(a, b, c):
        r = np.zeros(len(NODES))
        r[INDEX[a]] += 1
        r[INDEX[b]] -= 2
        r[INDEX[c]] += 1
        rows.append(r)
    for i in range(1, 10):
        second(("n", i - 1), ("n", i), ("n", i + 1))
    for h in range(6):
        for s in range(6):
            for v in range(5):
                if 0 < s < 5:
                    second(("c", h, s - 1, v), ("c", h, s, v), ("c", h, s + 1, v))
                if 0 < v < 4:
                    second(("c", h, s, v - 1), ("c", h, s, v), ("c", h, s, v + 1))
                second(("c", (h - 1) % 6, s, v), ("c", h, s, v), ("c", (h + 1) % 6, s, v))
    return np.array(rows)


def load():
    """(model of ink to linear RGB, target Lab per patch)"""
    data = _json("stationery-scan.json")
    ink = np.vstack([s["ink"] for s in data["native"]])
    linear = np.vstack([s["linear"] for s in data["native"]])
    model = InkModel.fit(ink, linear)
    model.learn_residual(ink, linear)
    target = np.vstack([data["printer"]["patches"], data["printer"]["dark"]])
    return model, scanread.to_lab(target)


def solve(model, target, start, rounds=100):
    m, rough = patch_weights(), _roughness()
    n = len(NODES)
    # Colour differences count less in vivid colours, as they do to the eye.
    c = 1 / (1 + 0.045 * np.hypot(target[:, 1], target[:, 2]))
    scale = np.stack([np.ones(len(target)), c, c], axis=1)
    rtr = SMOOTH ** 2 * rough.T @ rough

    # Light colours Brother prints without black stay without it: single black
    # dots would show as specks in skies and skin.
    no_black = start[:, 3] < 0.005

    def limited(x):
        x = np.clip(x, 0, LIMITS)
        x[no_black, 3] = 0
        x = x * np.minimum(1, TOTAL / np.maximum(x.sum(axis=1, keepdims=True), 1e-9))
        x[FIXED] = start[FIXED]
        return x

    def miss(x):
        return (scanread.to_lab(model.linear(m @ x)) - target) * scale

    def cost(x):
        d = x - start
        return ((miss(x) ** 2).sum() + ((SMOOTH * (rough @ d)) ** 2).sum()
                + ((KEEP * d) ** 2).sum())

    x, damping = limited(start.copy()), 1.0
    value = cost(x)
    for _ in range(rounds):
        ink, r, d = m @ x, miss(x), x - start
        jac = np.zeros(r.shape + (4,))
        for i in range(4):
            step = np.zeros(4)
            step[i] = 0.004
            low = np.maximum(ink - step, 0)
            jac[..., i] = ((scanread.to_lab(model.linear(ink + step))
                            - scanread.to_lab(model.linear(low))) * scale
                           / (ink + step - low)[:, i:i + 1])
        hess, grad = np.zeros((4 * n, 4 * n)), np.zeros((n, 4))
        for i in range(4):
            for j in range(4):
                hess[i::4, j::4] = m.T @ ((jac[..., i] * jac[..., j]).sum(1)[:, None] * m)
            hess[i::4, i::4] += rtr + KEEP[i] ** 2 * np.eye(n)
            grad[:, i] = m.T @ (jac[..., i] * r).sum(1) + rtr @ d[:, i] + KEEP[i] ** 2 * d[:, i]
        free = ~(((x <= 0) & (grad > 0)) | ((x >= LIMITS) & (grad < 0)))
        free[FIXED] = False
        free[no_black, 3] = False
        a = free.ravel()
        for _ in range(10):
            move = np.zeros(4 * n)
            move[a] = -np.linalg.solve(hess[np.ix_(a, a)] + damping * np.eye(a.sum()),
                                       grad.ravel()[a])
            trial = limited(x + move.reshape(n, 4))
            new = cost(trial)
            if new < value:
                break
            damping *= 5
        else:
            break
        done = value - new < 1e-5 * value
        x, value, damping = trial, new, damping / 3
        if done:
            break
    return x


def summary(lab, target):
    d = scanread.delta_e(lab, target)
    c = [np.hypot(v[:119, 1], v[:119, 2]).mean() for v in (lab, target)]
    return (f"dE mean {d.mean():.2f}, 95% {np.percentile(d, 95):.2f}, max {d.max():.2f}; "
            f"colour intensity {100 * c[0] / c[1] - 100:+.1f}%")


def main():
    model, target = load()
    x = solve(model, target, brother_table())
    print("predicted:", summary(scanread.to_lab(model.linear(patch_weights() @ x)), target))
    rows = [[round(float(v), 4) for v in row] for row in x]
    out = ['{', ' "source": "tools/rig/print/fit_scan.py from stationery-scan.json",',
           ' "units": "ink per plane C, M, Y, K as fractions of the top drop level",',
           ' "neutral": [']
    out.append(",\n".join(f"  {r}" for r in rows[:11]) + "\n ],")
    out.append(' "chroma": [')
    out.append(",\n".join(
        "  [\n" + ",\n".join(
            "   [" + ", ".join(str(rows[INDEX[("c", h, s, v)]]) for v in range(5)) + "]"
            for s in range(6)) + "\n  ]" for h in range(6)))
    out += [" ]", "}", ""]
    with open(os.path.join(DATA, "stationery-fit.json"), "w") as f:
        f.write("\n".join(out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
