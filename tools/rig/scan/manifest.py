#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""List the Windows scan captures for tests/integration/test_windows_scan.py.

    manifest.py DIR

DIR holds <set>/<case>.jsonl (proxy.py's trace), <case>.txt (the client's log)
and <case>-<page>.bmp or .dib (what Windows delivered), and cases-<x>.txt with
`case | wia or twain | fake arguments | client arguments` lines. sets.txt maps
each case file to its directory and group: `cases-a.txt m measured`. Writes
DIR/manifest.json with each case's settings, the SHA-256 of every file, and one
digest per page over its size and samples, in PNM form. Needs numpy.
"""
import hashlib
import json
import re
import struct
import sys
from pathlib import Path

import numpy as np

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import scandump  # noqa: E402

MODES = {"CGRAY": "color", "GRAY64": "gray", "TEXT": "lineart"}
DEFAULT_FRAME = [0, 0, 8267, 11692]  # TWAIN: A4, in 1/1000 in


def sha256(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def dib(path):
    """(width, height, PNM digest) of an uncompressed BMP or DIB."""
    data = path.read_bytes()
    if data[:2] == b"BM":
        start, head = struct.unpack("<I", data[10:14])[0], data[14:]
        pixels = data[start:]
    else:
        head, size = data, struct.unpack("<I", data[:4])[0]
        bits, used = struct.unpack("<H", data[14:16])[0], struct.unpack("<I", data[32:36])[0]
        pixels = data[size + 4 * (used or (1 << bits if bits <= 8 else 0)):]
    size, w, h, _, bits, comp = struct.unpack("<IiiHHI", head[:20])
    if comp:
        raise ValueError(f"{path}: compressed")
    stride = (w * bits + 31) // 32 * 4
    rows = np.frombuffer(pixels[:stride * abs(h)], np.uint8).reshape(abs(h), stride)
    if h > 0:
        rows = rows[::-1]
    if bits == 24:
        kind, raster = "P6", rows[:, :3 * w].reshape(-1, w, 3)[:, :, ::-1]
    else:
        n = 1 << bits
        grey = np.frombuffer(head[size:size + 4 * n], np.uint8).reshape(-1, 4)[:, 0]
        if bits == 8:
            kind, raster = "P5", grey[rows[:, :w]]
        else:
            black = grey[np.unpackbits(rows, axis=1)[:, :w]] == 0
            kind, raster = "P4", np.packbits(black, axis=1)
    digest = hashlib.sha256(f"{kind} {w} {abs(h)}\n".encode() + raster.tobytes())
    return w, abs(h), digest.hexdigest()


def case(root, folder, group, line):
    name, api, _, args = (x.strip() for x in line.split("|"))
    trace, log = root / folder / f"{name}.jsonl", root / folder / f"{name}.txt"
    out = {"name": f"{folder}/{name}", "api": api, "group": group,
           "trace": {"file": str(trace.relative_to(root)), "sha256": sha256(trace)},
           "log": {"file": str(log.relative_to(root)), "sha256": sha256(log)}}
    values = dict(v.split("=") for v in args.split() if "=" in v)
    feeder = args.startswith("adf") or values.get("1002") == "1"
    out["source"] = "adf" if feeder else "flatbed"
    files = sorted(root.glob(f"{folder}/{name}-[0-9]*.*"),
                   key=lambda p: int(re.search(r"-(\d+)\.\w+$", p.name)[1]))
    empty = not files or not files[0].stat().st_size
    x, y = int(values.get("6149", 0)), int(values.get("6150", 0))
    if api == "wia" and empty:  # Windows refused the area before scanning
        out.update(refused=True, mode={"3": "color", "2": "gray", "0": "lineart"}[values["4103"]],
                   dpi=int(values["6147"]), area_px=[x, y, int(values["6151"]), int(values["6152"])],
                   brightness=50, contrast=50)
        return out
    with trace.open() as f:
        streams = scandump.read_trace(f)
    scandump.check_pages(streams, len(files))
    pages = scandump.decode(str(trace)).pages
    req = pages[0].x_req.fields
    out.update(mode=MODES[req["M"]], dpi=int(req["R"].split(",")[0]),
               brightness=int(req["B"]), contrast=int(req["N"]), pages=[])
    lease = scandump.decode(str(trace)).lease
    if (lease["adf"] == 1) != feeder:
        raise ValueError("the feeder's state contradicts the source; brj refuses such scans")
    for path in files:
        w, h, digest = dib(path)
        out["pages"].append({"file": str(path.relative_to(root)), "sha256": sha256(path),
                             "width": w, "height": h, "pixels": digest})
    first = out["pages"][0]
    if api == "wia":
        whole = "6151" not in values and not feeder
        out["area_px"] = None if whole else [x, y, first["width"], first["height"]]
    else:
        # An untouched frame reads back as the image size, not as the A4 it stands for.
        frame = re.findall(r"returned layout rc=0 (.*)", log.read_text())
        frame = [round(float(v.replace(",", ".")) * 1000) for v in frame[0].split()] \
            if "layout" in values else DEFAULT_FRAME
        size = [frame[2] - frame[0], frame[3] - frame[1]]
        out["frame_mil"] = None if size == DEFAULT_FRAME[2:] and not feeder else size
    return out


def main():
    root = Path(sys.argv[1]).resolve()
    cases, excluded = [], []
    for line in (root / "sets.txt").read_text().splitlines():
        listing, folder, group = line.split()
        for entry in (root / listing).read_text().splitlines():
            if not entry.strip() or entry.startswith("#"):
                continue
            try:
                cases.append(case(root, folder, group, entry))
            except (ValueError, scandump.ScanError) as e:
                excluded.append({"name": f"{folder}/{entry.split('|')[0].strip()}",
                                 "reason": str(e)})
    names = [c["name"] for c in cases]
    if len(set(names)) != len(names):
        raise SystemExit("a case is listed twice")
    (root / "manifest.json").write_text(json.dumps(
        {"drivers": json.loads((root / "drivers.json").read_text()), "cases": cases,
         "excluded": excluded}, indent=1) + "\n")
    groups = {}
    for c in cases:
        groups[c["group"], c["api"]] = groups.get((c["group"], c["api"]), 0) + 1
    print(f"{len(cases)} cases", groups)
    for e in excluded:
        print("excluded", e["name"], e["reason"])


if __name__ == "__main__":
    main()
