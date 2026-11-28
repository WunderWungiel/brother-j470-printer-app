#!/usr/bin/env python3
"""Raw-socket sink standing in for the printer's port 9100.

usage: fake9100.py <port> <outdir>

Listens on 127.0.0.1:<port>. Each connection is read to EOF and saved as
<outdir>/job-N.hbp (N = 1, 2, ...). The file appears under that name only
once the connection has closed, so a present job-N.hbp is complete.
"""
import os
import socket
import sys


def main(argv):
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    port, outdir = int(argv[1]), argv[2]
    os.makedirs(outdir, exist_ok=True)
    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", port))
    srv.listen(4)
    n = 0
    while True:
        conn, _ = srv.accept()
        n += 1
        tmp = os.path.join(outdir, f".job-{n}.part")
        size = 0
        with conn, open(tmp, "wb") as f:
            while True:
                buf = conn.recv(1 << 16)
                if not buf:
                    break
                f.write(buf)
                size += len(buf)
        os.rename(tmp, os.path.join(outdir, f"job-{n}.hbp"))
        print(f"job-{n}.hbp: {size} bytes", flush=True)


if __name__ == "__main__":
    sys.exit(main(sys.argv))
