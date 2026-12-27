#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Stand-in for the scanner's TCP 54921 (docs/protocol/scan.md).

    fake54921.py --port P trace <case.jsonl> --pages N
    fake54921.py --port P replay <case.pcap>
    fake54921.py --port P synth [--busy] [--adf N] [--pages K] [--rows R]
                                [--width W] [--drop-after-rows N]
                                [--row-delay-ms N] [--greeting-delay-ms N]
                                [--last-row-marker PATH]

Listens on 127.0.0.1:P (P = 0 picks a free port) and prints
`listening <port>` on stdout once bound.

replay: connection i replays the capture's connection i. Device bytes are
sent as captured. Each captured client request is read from the client (up
to its 0x80; ESC R is 2 bytes) and compared byte for byte: on a mismatch
both are printed on stderr and the fake exits 3. If the client closes
early, the fake moves to the next connection. Once the capture's dialogue
is done, anything more from the client is a mismatch too. Exits 0 once
every connection is served or abandoned.

synth: a scripted grey device that serves connections until killed.
  --busy               greet every connection with -NG 401 and close
  --adf N              N pages in the feeder: lease adf=1, N pages scanned
  --pages K            pages for a glass scan (default 1)
  --rows R             rows per page (default 20)
  --width W            row length in bytes (default: the X request's A width)
  --drop-after-rows N  close the connection after N rows in all
  --row-delay-ms N     wait N ms before each row chunk (default 0)
  --greeting-delay-ms N  wait N ms after accept, before the greeting (default 0)
  --last-row-marker PATH  touch PATH after the final row, before end-of-page
Rows are raw (0x40) chunks holding a left-to-right gradient.
"""
import argparse
import os
import socket
import struct
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pcap  # noqa: E402
import scandump  # noqa: E402

GREETING_OK = b"+OK 200\r\n"
GREETING_BUSY = b"-NG 401\r\n"
Q_REPLY = bytes([0xC1, 0x00, 0x1C]) + bytes(27)  # 30 bytes (scan.md §3)


class ClientClosed(Exception):
    pass


def read_request(conn, buf):
    """One request (to 0x80, or the 2-byte ESC R) from conn; buf holds leftovers."""
    while True:
        if buf[:2] == b"\x1bR":
            req = bytes(buf[:2])
            del buf[:2]
            return req
        end = buf.find(b"\x80")
        if end >= 0:
            req = bytes(buf[:end + 1])
            del buf[:end + 1]
            return req
        data = conn.recv(65536)
        if not data:
            raise ClientClosed
        buf += data


def send(conn, data):
    try:
        conn.sendall(data)
    except (BrokenPipeError, ConnectionResetError):
        raise ClientClosed from None


def listen(port):
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(8)
    print(f"listening {srv.getsockname()[1]}", flush=True)
    return srv


# --- replay ---

def replay_conn(conn, stream, idx, strict=False):
    """Replays one captured connection. Returns False on a request mismatch."""
    buf = bytearray()
    try:
        for dirn, data in stream.events:
            if dirn == "s":
                send(conn, data)
                continue
            for want in scandump.parse_requests(data):
                got = read_request(conn, buf)
                if got != want.raw:
                    print(f"connection {idx + 1}: request differs from the capture\n"
                          f"  capture: {want.raw!r}\n  client:  {got!r}", file=sys.stderr)
                    return False
        if strict and stream.first_eof == "s":
            conn.shutdown(socket.SHUT_WR)
        # The capture's dialogue is over: the client should only close now.
        while True:
            data = buf or conn.recv(65536)
            if not data:
                return True
            print(f"connection {idx + 1}: client sent {bytes(data[:64])!r} after the "
                  f"captured dialogue", file=sys.stderr)
            return False
    except ClientClosed:
        print(f"connection {idx + 1}: client closed early", file=sys.stderr)
        return not strict
    except ConnectionResetError:
        return not strict


def run_replay(srv, path, pages=None):
    strict = pages is not None
    if strict:
        with open(path) as log:
            streams = scandump.read_trace(log)
        scandump.check_pages(streams, pages)
        srv.settimeout(120)
    else:
        streams = pcap.read_tcp_streams(path, scandump.PORT)
    for i, st in enumerate(streams):
        conn, _ = srv.accept()
        with conn:
            if strict:
                conn.settimeout(120)
            if not replay_conn(conn, st, i, strict):
                return 3
    return 0


# --- synth ---

def lease_reply(dpi, adf):
    w_px = round(210 * dpi / 25.4)
    h_mm, h_px = (0, 0) if adf else (295, 3484 * dpi // 300)
    body = f"{dpi},{dpi},{1 if adf else 2},213,{w_px},{h_mm},{h_px},".encode() + b"\0"
    return bytes([0x00]) + struct.pack("<H", len(body)) + body


def row_chunk(page, row):
    return struct.pack("<BHHBHHH", 0x40, 0x0007, page, 0x84, 0, 0, len(row)) + row


def page_end(page):
    return struct.pack("<BHHB", 0x82, 0x0007, page, 0x84) + bytes(4)


def synth_scan(conn, args, x):
    a = [int(v) for v in x.fields["A"].split(",")]
    width = args.width or a[2] - a[0]
    row = bytes(i * 255 // max(width - 1, 1) for i in range(width))
    pages = args.adf if args.adf else args.pages
    sent = 0
    for page in range(1, pages + 1):
        for _ in range(args.rows):
            if args.drop_after_rows is not None and sent >= args.drop_after_rows:
                return False
            if args.row_delay_ms:
                time.sleep(args.row_delay_ms / 1000)
            send(conn, row_chunk(page, row))
            sent += 1
        if page == pages and args.last_row_marker:
            with open(args.last_row_marker, "wb"):
                pass
        send(conn, page_end(page))
    send(conn, b"\x80")
    return True


def synth_conn(conn, args):
    if args.greeting_delay_ms:
        time.sleep(args.greeting_delay_ms / 1000)
    if args.busy:
        send(conn, GREETING_BUSY)
        return
    send(conn, GREETING_OK)
    buf, dpi = bytearray(), 300
    while True:
        req = scandump.parse_requests(read_request(conn, buf))[0]
        if req.type == "Q":
            send(conn, Q_REPLY)
        elif req.type == "I":
            dpi = int(req.fields["R"].split(",")[0])
            send(conn, lease_reply(dpi, args.adf > 0))
        elif req.type == "S":
            # Synthetic source acknowledgement, unverified on hardware.
            send(conn, b"\x80")
        elif req.type == "D":
            send(conn, bytes([0x80 if args.adf else 0xC2]))
        elif req.type == "X":
            print("received X", file=sys.stderr, flush=True)
            if not synth_scan(conn, args, req):
                return
        elif req.type == "R":
            send(conn, b"\x83")
            return


def run_synth(srv, args):
    while True:
        conn, _ = srv.accept()
        print("accepted scan connection", file=sys.stderr, flush=True)
        with conn:
            try:
                synth_conn(conn, args)
            except (ClientClosed, ConnectionResetError):
                pass


def main(argv):
    ap = argparse.ArgumentParser(description="fake scanner on TCP 54921")
    ap.add_argument("--port", type=int, required=True)
    sub = ap.add_subparsers(dest="cmd", required=True)
    rp = sub.add_parser("replay")
    rp.add_argument("pcap")
    tp = sub.add_parser("trace")
    tp.add_argument("jsonl")
    tp.add_argument("--pages", type=int, required=True)
    sp = sub.add_parser("synth")
    sp.add_argument("--busy", action="store_true")
    sp.add_argument("--adf", type=int, default=0)
    sp.add_argument("--pages", type=int, default=1)
    sp.add_argument("--rows", type=int, default=20)
    sp.add_argument("--width", type=int, default=0)
    sp.add_argument("--drop-after-rows", type=int, default=None)
    sp.add_argument("--row-delay-ms", type=int, default=0)
    sp.add_argument("--greeting-delay-ms", type=int, default=0)
    sp.add_argument("--last-row-marker")
    args = ap.parse_args(argv)
    if args.cmd == "synth" and (args.row_delay_ms < 0 or args.greeting_delay_ms < 0):
        sp.error("delays must be nonnegative")
    srv = listen(args.port)
    if args.cmd == "replay":
        return run_replay(srv, args.pcap)
    if args.cmd == "trace":
        return run_replay(srv, args.jsonl, pages=args.pages)
    return run_synth(srv, args)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
