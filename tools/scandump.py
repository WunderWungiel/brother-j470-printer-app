#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Decode a Brother TCP 54921 network-scan capture (dev-only tool).

    scandump.py <case.pcap> [--image out.pnm]

Prints the request/response dialogue of every 54921 connection in the
capture and, with --image, writes the reconstructed page(s). For several
pages, out.pnm becomes out-p1.pnm, out-p2.pnm, …

Protocol notes are in docs/protocol/scan.md. Python API:

    decode(path) -> Session
    page_to_pnm(page) -> bytes
"""
import os
import shutil
import struct
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pcap  # noqa: E402

PORT = 54921

# chunk header ids
CHUNK_DATA = 0x64      # JPEG: payload is a slice of one JPEG stream
CHUNK_ROW = 0x42       # RLENGTH: payload is one PackBits-coded scan row
CHUNK_RAW_ROW = 0x40   # RLENGTH: payload is one uncompressed row (PackBits would not shrink it)
CHUNK_PAGE_END = 0x82
SESSION_END = 0x80


class ScanError(Exception):
    pass


class Request:
    def __init__(self, type_, fields, args, raw):
        self.type, self.fields, self.args, self.raw = type_, fields, args, raw

    def __repr__(self):
        parts = [f"{k}={v}" for k, v in self.fields.items()] + self.args
        return f"ESC {self.type}  " + "  ".join(parts)


class Page:
    def __init__(self, number):
        self.number = number
        self.encoding = None   # 'JPEG' | 'RLENGTH' | 'NONE' (from the X request's C=)
        self.mode = None       # 'CGRAY' | 'GRAY64' | 'TEXT'
        self.dpi = None        # (x, y)
        self.width = self.height = None
        self.data = bytearray()
        self.rows = []         # decoded rows (RLENGTH pages)
        self.chunks = []       # header tuples, for the dump
        self.payload_bytes = 0  # chunk payload bytes received, any encoding
        self.end_header = None
        self.x_req = None      # the X request this page answers


class Session:
    def __init__(self):
        self.connections = []  # list of list[(dir, item)] dialogues for the dump
        self.status = []
        self.requests = []
        self.query_reply = None
        self.lease = None      # parsed I reply
        self.pages = []
        self.greetings = []    # raw greeting line of every connection
        self.after_x = b""     # client bytes after an X request that are not a request (ESC R = cancel)


def unpackbits(src):
    """PackBits: n<128 -> n+1 literal bytes; n>128 -> next byte repeated 257-n times; 128 no-op."""
    out, p = bytearray(), 0
    while p < len(src):
        n = src[p]
        p += 1
        if n < 128:
            if p + n + 1 > len(src):
                raise ScanError("PackBits literal overruns row")
            out += src[p:p + n + 1]
            p += n + 1
        elif n > 128:
            if p >= len(src):
                raise ScanError("PackBits repeat missing its byte")
            out += bytes([src[p]]) * (257 - n)
            p += 1
    return bytes(out)


def parse_requests(buf):
    """Split client bytes into Request objects. Each is ESC <type> \\n fields… 0x80."""
    out, p = [], 0
    while p < len(buf):
        if buf[p] != 0x1B:
            raise ScanError(f"client byte {buf[p]:#x} at {p}: expected ESC")
        if buf[p:p + 2] == b"\x1bR":   # cancel: 2 bytes, no LF, no 0x80
            out.append(Request("R", {}, [], b"\x1bR"))
            p += 2
            continue
        q = buf.index(b"\x80", p)
        body = buf[p + 1:q].decode("ascii")
        lines = body.split("\n")
        type_ = lines[0]
        fields, args = {}, []
        for ln in lines[1:]:
            if not ln:
                continue
            if "=" in ln:
                k, v = ln.split("=", 1)
                fields[k] = v
            else:
                args.append(ln)
        out.append(Request(type_, fields, args, bytes(buf[p:q + 1])))
        p = q + 1
    return out


def parse_lease(reply):
    """I reply: u8 status, u16 LE length, ASCII 'xdpi,ydpi,adf,w_mm,w_px,h_mm,h_px,' NUL."""
    if len(reply) < 3:
        return None
    n = struct.unpack("<H", reply[1:3])[0]
    vals = reply[3:3 + n].rstrip(b"\0").decode("ascii").strip(",").split(",")
    keys = ["xdpi", "ydpi", "adf", "width_mm", "width_px", "height_mm", "height_px"]
    return {"status": reply[0], **dict(zip(keys, (int(v) for v in vals)))}


def _parse_chunks(sess, buf, p, x_req):
    """Consume image chunks from buf[p:]; return new p. Stops at session end or data end."""
    # A client byte (ESC R) can split the server data mid-page: carry on the
    # page this X request left open.
    last = sess.pages[-1] if sess.pages else None
    page = last if last and last.x_req is x_req and last.end_header is None else None
    while p < len(buf):
        hid = buf[p]
        if hid == SESSION_END and p + 1 == len(buf):
            return p + 1
        if hid in (CHUNK_DATA, CHUNK_ROW, CHUNK_RAW_ROW):
            if p + 12 > len(buf):
                raise ScanError(f"truncated chunk header at {p}")
            h = struct.unpack("<BHHBHHH", buf[p:p + 12])
            n = h[6]
            num = h[2]
            if page is None or page.number != num:
                page = _page(sess, num, x_req)
            page.chunks.append(h)
            payload = buf[p + 12:p + 12 + n]
            page.payload_bytes += len(payload)
            if hid == CHUNK_ROW:
                page.rows.append(unpackbits(payload))
            elif hid == CHUNK_RAW_ROW:
                page.rows.append(bytes(payload))
            else:
                page.data += payload
            p += 12 + n
        elif hid == CHUNK_PAGE_END:
            if page is None:
                page = _page(sess, struct.unpack("<H", buf[p + 3:p + 5])[0], x_req)
            page.end_header = bytes(buf[p:p + 10])
            p += 10
            page = None
        elif hid == SESSION_END:
            return p + 1
        else:
            # a 1-byte status (e.g. no paper) or a new reply: let the caller handle it
            return p
    return p


def _page(sess, num, x_req):
    pg = Page(num)
    pg.x_req = x_req
    f = x_req.fields if x_req else {}
    pg.encoding = f.get("C")
    pg.mode = f.get("M")
    if "R" in f:
        pg.dpi = tuple(int(v) for v in f["R"].split(","))
    if "A" in f:
        a = [int(v) for v in f["A"].split(",")]
        pg.width, pg.height = a[2] - a[0], a[3] - a[1]
    sess.pages.append(pg)
    return pg


def decode(path):
    sess = Session()
    for st in pcap.read_tcp_streams(path, PORT):
        dialogue = []
        sess.connections.append(dialogue)
        last = None
        for dirn, data in st.events:
            if dirn == "c":
                reqs = parse_requests(data)
                for r in reqs:
                    dialogue.append(("c", r))
                    if r.type == "R":
                        sess.after_x += r.raw
                sess.requests.extend(reqs)
                if reqs and reqs[-1].type != "R":
                    last = reqs[-1]
                continue
            p = 0
            if last is None:  # greeting
                end = data.index(b"\n") + 1 if b"\n" in data else len(data)
                sess.greetings.append(bytes(data[:end]))
                line = data[:end].decode("ascii", "replace").strip()
                sess.status.append(line)
                dialogue.append(("s", f"status {line!r}"))
                p = end
            while p < len(data):
                if last is not None and last.type == "X":
                    q = _parse_chunks(sess, data, p, last)
                    if q > p:
                        dialogue.append(("s", f"image data {q - p} bytes"))
                        p = q
                        continue
                rest = bytes(data[p:])
                if last is not None and last.type == "I":
                    sess.lease = parse_lease(rest)
                    dialogue.append(("s", f"lease {sess.lease}"))
                elif last is not None and last.type == "Q":
                    sess.query_reply = rest
                    dialogue.append(("s", f"query reply {rest.hex(' ')}"))
                else:
                    dialogue.append(("s", f"reply {rest.hex(' ')}"))
                p = len(data)
    for pg in sess.pages:
        pg.data = bytes(pg.data)
        if pg.rows and pg.height is None:
            pg.height = len(pg.rows)
    return sess


def _whiten_below(pnm, row):
    """Set every row >= row of a P6/P5 image to white."""
    magic = pnm[:2]
    # header is 'Px\n<w> <h>\n255\n' as djpeg writes it
    parts = pnm.split(b"\n", 3)
    w, h = (int(v) for v in parts[1].split())
    body = bytearray(parts[3])
    rb = w * (3 if magic == b"P6" else 1)
    if row < h:
        body[row * rb:] = b"\xff" * ((h - row) * rb)
    return b"\n".join(parts[:3]) + b"\n" + bytes(body)


def page_to_pnm(page):
    """Return the page as PNM bytes: P6 for colour, P5 for grey, P4 for line-art."""
    if page.encoding == "JPEG":
        djpeg = shutil.which("djpeg")
        if not djpeg:
            raise ScanError("JPEG page needs djpeg (libjpeg-turbo) to convert")
        r = subprocess.run([djpeg, "-pnm"], input=page.data, capture_output=True)
        # rc 2 = warnings only. ADF pages are truncated JPEGs: SOF claims the
        # requested height, data stops at the paper's end, then EOI. libjpeg
        # fills the rest grey; brscan4 fills it white. The last chunk's row
        # counter says how many rows the device really sent.
        if r.returncode not in (0, 2) or not r.stdout:
            raise ScanError(f"djpeg failed: {r.stderr.decode(errors='replace').strip()}")
        out = r.stdout
        if r.returncode == 2 and b"premature end" in r.stderr and page.chunks:
            out = _whiten_below(out, page.chunks[-1][4])
        return out
    if page.encoding == "RLENGTH":
        # The device may end a page a few rows short of the requested area
        # (flatbed travel limit); brscan4 pads with white to the requested
        # height, and so do we.
        w, h = page.width, page.height
        if page.mode == "TEXT":
            rb, white = (w + 7) // 8, 0x00   # PBM: 1 = black, same bit sense as the device
            hdr = f"P4\n{w} {h}\n"
        else:
            rb, white = w, 0xFF
            hdr = f"P5\n{w} {h}\n255\n"
        for i, r in enumerate(page.rows):
            if len(r) != rb:
                raise ScanError(f"row {i}: {len(r)} bytes, expected {rb}")
        rows = page.rows[:h] + [bytes([white]) * rb] * max(0, h - len(page.rows))
        return hdr.encode() + b"".join(rows)
    raise ScanError(f"unsupported encoding {page.encoding} for mode {page.mode}")


def main(argv):
    import argparse
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[1])
    ap.add_argument("pcap")
    ap.add_argument("--image", help="write reconstructed page(s) as PNM")
    a = ap.parse_args(argv)
    s = decode(a.pcap)
    for i, dialogue in enumerate(s.connections):
        print(f"--- connection {i + 1}")
        for dirn, item in dialogue:
            print(("C> " if dirn == "c" else "S< ") + str(item))
    for pg in s.pages:
        got = f" ({len(pg.rows)} rows sent)" if pg.rows else ""
        print(f"page {pg.number}: {pg.mode} {pg.encoding} {pg.dpi} {pg.width}x{pg.height}{got} "
              f"{len(pg.chunks)} chunks {pg.payload_bytes} bytes end={pg.end_header and pg.end_header.hex(' ')}")
    if a.image:
        base, ext = os.path.splitext(a.image)
        for pg in s.pages:
            out = a.image if len(s.pages) == 1 else f"{base}-p{pg.number}{ext}"
            with open(out, "wb") as f:
                f.write(page_to_pnm(pg))
            print(f"wrote {out}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
