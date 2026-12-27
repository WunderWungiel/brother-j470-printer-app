#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Raw-socket sink standing in for the printer's port 9100.

usage: fake9100.py <port> <outdir> [close-delay-seconds]

Listens on 127.0.0.1:<port>. Each connection is read to EOF and saved as
<outdir>/job-N.hbp (N = 1, 2, ...). The file appears under that name only
once the connection has closed, so a present job-N.hbp is complete.

A connection that opens with PJL queries for print head data is answered with
a made-up neutral head, as the printer would, and is not counted as a job.
"""
import os
import re
import socket
import sys
import time


UEL = b"\x1b%-12345X"


def head_value(name):
    """Hex data plus its 8-bit sum, or None for an unknown query."""
    if name.startswith("DROPLETCORRECTION"):
        data = bytes([0x03, 0xE8] * 4)
    elif name.startswith("KCMYRATIO"):
        data = bytes([0x80] * 16)
    elif name.startswith("KCMYCORRECTION"):
        data = bytes(85)
    elif re.fullmatch(r"[KCMY][123]PARAM[012]", name):
        data = bytes(11 if name.endswith("2") else 100)
    else:
        return None
    return (data + bytes([sum(data) & 0xFF])).hex().upper()


def answer_head(conn, data):
    """Serves queries until the peer closes; data is what was read so far."""
    asked = 0
    while True:
        *lines, data = data.split(b"\r\n")
        for line in lines:
            name = line.split(b" ")[-1].decode("ascii", "replace")
            value = head_value(name)
            reply = f'"{value}"' if value else "?"
            conn.sendall(f"@PJL DINQUIRE {name}\r\n{reply}\r\n\f".encode())
            asked += 1
        buf = conn.recv(1 << 16)
        if not buf:
            return asked
        data += buf


def main(argv):
    if len(argv) not in (3, 4):
        print(__doc__, file=sys.stderr)
        return 2
    port, outdir = int(argv[1]), argv[2]
    close_delay = float(argv[3]) if len(argv) == 4 else 0
    os.makedirs(outdir, exist_ok=True)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(4)
    print(f"listening on 127.0.0.1:{port}", flush=True)
    n = 0
    while True:
        conn, _ = srv.accept()
        first = conn.recv(1 << 16)
        if first.startswith(UEL + b"@PJL DINQUIRE "):
            with conn:
                asked = answer_head(conn, first)
            print(f"head data: {asked} queries", flush=True)
            continue
        n += 1
        tmp = os.path.join(outdir, f".job-{n}.part")
        size = 0
        with conn, open(tmp, "wb") as f:
            buf = first
            while buf:
                f.write(buf)
                size += len(buf)
                buf = conn.recv(1 << 16)
            if close_delay:
                time.sleep(close_delay)
        os.rename(tmp, os.path.join(outdir, f"job-{n}.hbp"))
        print(f"job-{n}.hbp: {size} bytes", flush=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
