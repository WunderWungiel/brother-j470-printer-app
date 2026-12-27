#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decode a Brother HBP (MFC-J470DW inkjet) print stream.

usage: hbpdump.py <file.hbp> [--strict] [--json] [--rows] [--summary]

Default output: one line per command (offset, name, params, payload length),
with runs of raster rows collapsed. --rows prints every row. --json emits a
JSON object {commands:[...], pages:[...]} instead. --summary prints only the
per-page summary. --strict exits 1 if any byte is not claimed by a known
command, or a row has a form Brother never sends (a 0x00 control byte,
literals after a 31-zero field, a zero literal byte, or a width that
differs from the page's other rows).

The grammar is documented in docs/protocol/hbp.md. Stdlib only.
"""
import json
import sys

PLANES_COLOR = ("C", "M", "Y", "K")
PLANES_MONO = ("K",)


def bits_per_pixel(page):
    """I 0x4x: 4 bpp, levels 0..4. I 0x3x: 2 bpp, levels 0..3."""
    return 2 if (page.get("I") or 0) & 0xF0 == 0x30 else 4


def pixels_per_byte(page):
    return 8 // bits_per_pixel(page)


class HbpError(Exception):
    pass


def unpack_row(payload):
    """Decompress one G payload.

    Each control byte c emits (c & 0x1f) zero bytes, then copies the next
    (c >> 5) bytes literally.
    """
    out = bytearray()
    i, n = 0, len(payload)
    while i < n:
        c = payload[i]
        i += 1
        out += bytes(c & 0x1F)
        lit = c >> 5
        if i + lit > n:
            raise HbpError("row literal overruns payload")
        out += payload[i:i + lit]
        i += lit
    return bytes(out)


def row_form_error(payload):
    """None if the payload has the form every Brother row has (hbp.md §4.3).

    Brother never sends a 0x00 control byte, literals in a control byte whose
    zero field is 31, or a zero literal byte.
    """
    i, n = 0, len(payload)
    while i < n:
        c = payload[i]
        lit = c >> 5
        if c == 0:
            return f"0x00 control byte at {i}"
        if (c & 0x1F) == 31 and lit:
            return f"literals after a 31-zero field (0x{c:02x}) at {i}"
        if 0 in payload[i + 1:i + 1 + lit]:
            return f"zero literal byte after control at {i}"
        i += 1 + lit
    return None


def strict_row_errors(pages):
    """Row problems --strict rejects: non-Brother row forms, and G rows that
    decode to a different width from the page's first one (the device does
    not pad short rows; it reads their tail from the following bytes)."""
    errs = []
    for pi, page in enumerate(pages, 1):
        width = None
        for qi, ps in enumerate(page["passes"], 1):
            for slot, payload in ps["rows"]:
                where = f"page {pi} pass {qi} slot {slot}"
                e = row_form_error(payload)
                if e:
                    errs.append(f"{where}: {e}")
                w = len(unpack_row(payload))
                if width is None:
                    width = w
                elif w != width:
                    errs.append(f"{where}: row width {w}, page rows are {width}")
                if len(errs) >= 20:
                    return errs
    return errs


def _u16(d, p):
    if p + 2 > len(d):
        raise HbpError("truncated u16")
    return int.from_bytes(d[p:p + 2], "little")


def _i16(d, p):
    return int.from_bytes(d[p:p + 2], "little", signed=True)


class Cmd:
    __slots__ = ("off", "name", "params", "length", "payload")

    def __init__(self, off, name, params=None, length=0, payload=None):
        self.off, self.name, self.params, self.length, self.payload = off, name, params or {}, length, payload

    def as_json(self):
        return {"off": self.off, "cmd": self.name, "params": self.params, "len": self.length}


def _parse_header(d, p, cmds):
    """Page header: R (after 4Y, if any) ... X. Returns (offset after X, fields)."""
    f = {}
    while True:
        if p >= len(d):
            raise HbpError("unterminated page header")
        o, c = p, d[p]
        if c == 0x52:                            # R <2 bytes>
            f["R"] = d[p + 1:p + 3].hex(); cmds.append(Cmd(o, "R", {"data": f["R"]})); p += 3
        elif c == 0x49:                          # I <mode byte>
            f["I"] = d[p + 1]
            cmds.append(Cmd(o, "I", {"mode": _mode(d[p + 1]), "raw": d[p + 1]})); p += 2
        elif d[p:p + 2] == b"4Y":                # Windows: the login name, NUL-terminated
            end = d.find(b"\0", p)
            if end < 0:
                raise HbpError(f"unterminated 4Y at {o}")
            f["user"] = d[p + 2:end].decode("latin-1")
            cmds.append(Cmd(o, "4Y", {"user": f["user"]})); p = end + 1
        elif c == 0x71:                          # q <2 bytes>: JPEG jobs
            f["q"] = d[p + 1:p + 3].hex(); cmds.append(Cmd(o, "q", {"data": f["q"]})); p += 3
        elif c == 0x70:                          # p <u16> <u16>: JPEG width and height
            f["jpeg_size"] = [_u16(d, p + 1), _u16(d, p + 3)]
            cmds.append(Cmd(o, "p", {"size": f["jpeg_size"]})); p += 5
        elif c == 0x68:                          # h <u8>: JPEG jobs
            f["h"] = d[p + 1]; cmds.append(Cmd(o, "h", {"v": d[p + 1]})); p += 2
        elif d[p:p + 2] == b"2S":                  # duplex mode 0 normal, 1 Duplex1, 2 Duplex2
            f["duplex_mode"] = d[p + 2]; cmds.append(Cmd(o, "2S", {"duplex_mode": d[p + 2]})); p += 3
        elif d[p:p + 2] == b"2R":                # duplex side: 1 front, 2 back
            f["duplex_side"] = d[p + 2]; cmds.append(Cmd(o, "2R", {"side": d[p + 2]})); p += 3
        elif d[p:p + 2] == b"US":                # u16 length + opaque block
            n = _u16(d, p + 2)
            f["US"] = d[p + 4:p + 4 + n].hex()
            cmds.append(Cmd(o, "US", {"data": f["US"]}, n)); p += 4 + n
        elif c == 0x4D:                          # M <u8>
            f["M"] = d[p + 1]; cmds.append(Cmd(o, "M", {"v": d[p + 1]})); p += 2
        elif c == 0x44:                          # D <u8>: bidirectional 0 on, 0xff off
            f["bidir_off"] = d[p + 1] == 0xFF; cmds.append(Cmd(o, "D", {"v": d[p + 1]})); p += 2
        elif c == 0x4E:                          # N <id> <u8>
            key = {4: "thickness", 5: "media"}.get(d[p + 1], f"N{d[p + 1]}")
            f[key] = d[p + 2]; cmds.append(Cmd(o, "N", {"id": d[p + 1], "v": d[p + 2]})); p += 3
        elif c == 0x50:                          # P <u8> <u8> <u8>: see hbp.md
            f["P"] = [d[p + 1], d[p + 2], d[p + 3]]
            cmds.append(Cmd(o, "P", {"a": d[p + 1], "b": d[p + 2], "c": d[p + 3]})); p += 4
        elif c == 0x54:                          # T <u8>
            f["T"] = d[p + 1]; cmds.append(Cmd(o, "T", {"v": d[p + 1]})); p += 2
        elif c == 0x73:                          # s <u8>: paper size code
            f["size_code"] = d[p + 1]; cmds.append(Cmd(o, "s", {"size": d[p + 1]})); p += 2
            if d[p - 1] == 0xFF:                 # custom paper: its width, 1/90 in
                f["custom_width"] = _u16(d, p); p += 2
        elif c == 0x53:                          # S <i16 x4>: margins
            m = [_i16(d, p + 1 + 2 * k) for k in range(4)]
            f["margins"] = m; cmds.append(Cmd(o, "S", {"margins": m})); p += 9
        elif c == 0x79:                          # y <u8>
            f["y"] = d[p + 1]; cmds.append(Cmd(o, "y", {"v": d[p + 1]})); p += 2
        elif c == 0x59:                          # Y <u16>
            f["Y"] = _u16(d, p + 1); cmds.append(Cmd(o, "Y", {"v": f["Y"]})); p += 3
        elif c == 0x58:                          # X: end of header
            cmds.append(Cmd(o, "X")); p += 1
            return p, f
        else:
            raise HbpError(f"unknown header byte 0x{c:02x} at {o}")


def _mode(i):
    return "color" if i & 1 else "mono"


def parse(d, keep_rows=False):
    """Return (commands, pages). Raises HbpError on an unknown byte."""
    try:
        return _parse(d, keep_rows)
    except IndexError:
        raise HbpError("truncated stream") from None


def _parse_jpeg_body(d, p, cmds, page):
    """Blocks 'G' u16 length, 0, data; 'G' 0 0 0xff ends the page."""
    out = []
    while True:
        if d[p] != 0x47:
            raise HbpError(f"expected a JPEG block at {p}")
        n, flag = _u16(d, p + 1), d[p + 3]
        cmds.append(Cmd(p, "G", {"flag": flag}, n))
        if n + flag == 0xFF and not n:
            break
        if flag or not n or p + 4 + n > len(d):
            raise HbpError(f"bad JPEG block at {p}")
        out.append(d[p + 4:p + 4 + n]); p += 4 + n
    page["jpeg"] = b"".join(out)
    return p + 4


def _parse(d, keep_rows):
    cmds, pages = [], []
    p, n = 0, len(d)
    page = None
    family = None
    state = "job"
    while p < n:
        o, c = p, d[p]
        if c == 0 and state == "job":
            q = p
            while q < n and d[q] == 0:
                q += 1
            cmds.append(Cmd(o, "NUL", {"count": q - p}, q - p)); p = q
            continue
        if d[p:p + 2] == b"\x1b|" and state == "job":  # ESC | <3 bytes>: 1 dots, 2 JPEG
            family = {1: "dots", 2: "jpeg"}.get(d[p + 2])
            if family is None:
                raise HbpError(f"unknown stream family {d[p + 2]} at {o}")
            cmds.append(Cmd(o, "ESC|", {"data": d[p + 2:p + 5].hex()})); p += 5
        elif d[p:p + 2] == b"\x1b@":             # reset; also ends a last page without FF
            cmds.append(Cmd(o, "ESC@")); p += 2
            state = "job"
        elif state == "job" and (c == 0x52 or d[p:p + 2] == b"4Y"):   # page start
            page = {"index": len(pages) + 1, "header": None, "mode": None, "passes": [],
                    "feed_total": 0, "rows": 0, "pending_D": None, "family": family,
                    "bands": 0, "more_pages": False}
            pages.append(page)
            p, page["header"] = _parse_header(d, p, cmds)
            page["R"], page["I"] = page["header"].pop("R"), page["header"].pop("I", None)
            if page["I"] is None:
                raise HbpError(f"header without I at {o}")
            page["mode"] = _mode(page["I"])
            q = p
            while d[q] == 0:
                q += 1
            page["padding"] = q - p
            cmds.append(Cmd(p, "NUL", {"count": q - p}, q - p)); p = q
            if family == "jpeg":
                p = _parse_jpeg_body(d, p, cmds, page)
            state = "body"
        elif state == "body" and c == 0x49:      # I <mode byte>: Windows starts every band with one
            cmds.append(Cmd(o, "I", {"mode": _mode(d[p + 1]), "raw": d[p + 1]})); p += 2
            if d[p - 1] != page["I"]:
                raise HbpError(f"body I differs from the header's at {o}")
            page["bands"] += 1
        elif state == "body" and c == 0x74:      # t: another page of a one-sided job follows
            cmds.append(Cmd(o, "t")); p += 1
            page["more_pages"] = True
        elif state == "body" and c == 0x46:      # F <u16>: paper feed, 1/24000 in
            v = _u16(d, p + 1)
            cmds.append(Cmd(o, "F", {"feed": v})); page["feed_total"] += v; p += 3
            page["cur_feed"] = page.get("cur_feed", 0) + v
        elif state == "body" and c == 0x44:      # D <u8>: only present with bidirectional printing
            cmds.append(Cmd(o, "D", {"v": d[p + 1]})); p += 2
            page["pending_D"] = d[p - 1]
        elif state == "body" and c in (0x69, 0x76):   # i (pass start), v
            cmds.append(Cmd(o, chr(c))); p += 1
            if c == 0x69:
                page["passes"].append({"D": page["pending_D"], "slots": 0, "rows": [],
                                       "feed_before": page.get("cur_feed", 0)})
                page["cur_feed"] = 0
                page["pending_D"] = None
        elif state == "body" and c == 0x54:      # T <u16>
            v = _u16(d, p + 1)
            cmds.append(Cmd(o, "T", {"v": v})); p += 3
            if page["passes"]:
                page["passes"][-1]["T"] = v
        elif state == "body" and c == 0x47:      # G <u16 len> <compressed row>
            L = _u16(d, p + 1)
            if p + 3 + L > n:
                raise HbpError(f"G payload overruns file at {o}")
            pl = d[p + 3:p + 3 + L]
            cmds.append(Cmd(o, "G", {}, L, pl if keep_rows else None)); p += 3 + L
            _add_row(page, pl if keep_rows else b"\x00")
        elif state == "body" and c == 0x5A:      # Z: empty row
            cmds.append(Cmd(o, "Z")); p += 1
            _add_row(page, None)
        elif state == "body" and c == 0x0C:      # FF: page end
            cmds.append(Cmd(o, "FF")); p += 1
            state = "job"
        else:
            raise HbpError(f"unknown byte 0x{c:02x} in state {state} at {o}")
    if state != "job":
        raise HbpError("stream ends inside a page")
    return cmds, pages


def _add_row(page, payload):
    if not page["passes"]:
        raise HbpError("raster row before pass start")
    ps = page["passes"][-1]
    ps["slots"] += 1
    page["rows"] += 1
    if payload is not None and payload != b"\x00":
        ps["rows"].append((ps["slots"] - 1, payload))
    elif payload is None:
        pass


def planes_for(page):
    return PLANES_MONO if page["mode"] == "mono" else PLANES_COLOR


def page_summary(page):
    h = page["header"] or {}
    np_ = len(planes_for(page))
    return {
        "page": page["index"], "mode": page["mode"], "passes": len(page["passes"]),
        "slots_per_pass": sorted({ps["slots"] for ps in page["passes"]}),
        "rows_per_plane": page["rows"] // np_ if np_ else 0,
        "feed_total": page["feed_total"], "T": sorted({ps.get("T") for ps in page["passes"]} - {None}),
        "size_code": h.get("size_code"), "media": h.get("media"), "thickness": h.get("thickness"),
        "margins": h.get("margins"),
        "duplex_side": h.get("duplex_side"), "duplex_mode": h.get("duplex_mode"),
        "bidir_off": h.get("bidir_off"), "P": h.get("P"), "US": h.get("US"),
        "R": page.get("R"), "I": page.get("I"),
        "D": sorted({ps["D"] for ps in page["passes"]} - {None}),
        "pass_feeds": sorted({ps["feed_before"] for ps in page["passes"][1:]}),
    }


def border_class(header):
    """'borderless' (S[0] < 0), 'envelope' (S[0] >= 400) or 'bordered'."""
    s0 = (header.get("margins") or [0])[0]
    return "borderless" if s0 < 0 else "envelope" if s0 >= 400 else "bordered"


# Imageable width in 1/600 in per (size code, border class): decompressed row
# bytes x 2, measured from the captures (hbp.md section 7). The same in both modes.
IMAGEABLE_WIDTH_600 = {
    (0, "bordered"): 4952, (0, "borderless"): 5088,      # Letter
    (1, "bordered"): 4808, (1, "borderless"): 4944,      # A4
    (3, "bordered"): 4200,                               # Executive
    (6, "envelope"): 3680,                               # C5
    (7, "bordered"): 3352,                               # A5
    (10, "envelope"): 2456,                              # DL
    (11, "bordered"): 2328, (11, "borderless"): 2464,    # A6
    (12, "envelope"): 2328,                              # #10
    (13, "envelope"): 2176,                              # Monarch
    (19, "bordered"): 2856, (19, "borderless"): 2984,    # 5x8
    (20, "bordered"): 2256, (20, "borderless"): 2384,    # 4x6
    (24, "bordered"): 1952, (24, "borderless"): 2088,    # Photo L (3.5x5)
    (25, "bordered"): 2840, (25, "borderless"): 2976,    # Photo 2L (5x7)
}
ROW_PITCH_UNITS = 80                     # nozzle pitch: 1/300 in in F units (1/24000 in)
FEED_UNITS_PER_INCH = 24000


def page_resolution(page):
    """(x_dpi, y_dpi) of a decoded page, or None for an empty page.

    y: the finest spacing between row positions (pass feed + slot * nozzle pitch).
    x: row pixels against the known imageable width for the size code.
    """
    import math
    planes = planes_for(page)
    ys, width = {}, None
    y = 0
    for ps in page["passes"]:
        y += ps["feed_before"]
        for s, pl in ps["rows"]:
            ys.setdefault(s % len(planes), set()).add(y + (s // len(planes)) * ROW_PITCH_UNITS)
            if width is None and pl != b"\x00":
                width = len(unpack_row(pl)) * pixels_per_byte(page)
    step = 0
    for plane_ys in ys.values():
        srt = sorted(plane_ys)
        for a, b in zip(srt, srt[1:]):
            step = math.gcd(step, b - a)
    if not step:
        return None
    h = page["header"] or {}
    key = (h.get("size_code"), border_class(h))
    x = round(width * 600 / IMAGEABLE_WIDTH_600[key]) if key in IMAGEABLE_WIDTH_600 and width else None
    return (x, FEED_UNITS_PER_INCH // step)


def decode_planes(d):
    """Return per page a dict plane -> list of decompressed rows (bytes), in stream order.

    Rows are assigned to planes round-robin within each pass; Z rows decode as
    all zero of the row width seen on that page.
    """
    _, pages = parse(d, keep_rows=True)
    out = []
    for page in pages:
        planes = planes_for(page)
        res = {pl: [] for pl in planes}
        width = None
        for ps in page["passes"]:
            filled = dict(ps["rows"])
            for s in range(ps["slots"]):
                pl = planes[s % len(planes)]
                if s in filled:
                    r = unpack_row(filled[s])
                    width = width or len(r)
                    res[pl].append(r)
                else:
                    res[pl].append(None)
        for pl in planes:
            res[pl] = [r if r is not None else bytes(width or 0) for r in res[pl]]
        out.append({"page": page["index"], "mode": page["mode"], "bpp": bits_per_pixel(page),
                    "width_bytes": width, "planes": res})
    return out


def _collapse(cmds):
    last, run = None, []
    for c in cmds:
        if c.name in ("G", "Z") and last in ("G", "Z", None) and (not run or run[0].name == c.name):
            run.append(c); last = c.name; continue
        if run:
            yield run
            run = []
        if c.name in ("G", "Z"):
            run = [c]; last = c.name
        else:
            last = c.name
            yield [c]
    if run:
        yield run


def main(argv):
    args = [a for a in argv[1:] if not a.startswith("--")]
    flags = {a for a in argv[1:] if a.startswith("--")}
    if len(args) != 1:
        print(__doc__, file=sys.stderr)
        return 2
    d = open(args[0], "rb").read()
    try:
        cmds, pages = parse(d, keep_rows="--strict" in flags)
        err = None
        if "--strict" in flags:
            bad = strict_row_errors(pages)
            if bad:
                err = "; ".join(bad[:5]) + (f" (and {len(bad) - 5} more)" if len(bad) > 5 else "")
    except HbpError as e:
        err = str(e)
        cmds, pages = [], []
    if "--json" in flags:
        print(json.dumps({"error": err, "commands": [c.as_json() for c in cmds] if "--rows" in flags else None,
                          "pages": [page_summary(p) for p in pages]}))
    elif "--summary" in flags:
        for p in pages:
            print(json.dumps(page_summary(p)))
    else:
        groups = ([c] for c in cmds) if "--rows" in flags else _collapse(cmds)
        for g in groups:
            c = g[0]
            if len(g) > 1:
                print(f"{c.off:10d}  {c.name}×{len(g)}  bytes={sum(x.length for x in g)}")
            else:
                ps = " ".join(f"{k}={v}" for k, v in c.params.items())
                print(f"{c.off:10d}  {c.name:5s} {ps}" + (f"  len={c.length}" if c.length else ""))
    if err:
        print(f"ERROR: {err}", file=sys.stderr)
        return 1 if "--strict" in flags else 0
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
