#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Record serial scanner connections. Both ends are loopback-only for preflight."""
import argparse
import base64
import json
from pathlib import Path
import select
import socket
import time

PRIVATE = Path(__file__).resolve().parents[3] / "fixtures/private/re/scan"


def record(log, kind, data=b""):
    print(json.dumps([time.monotonic_ns(), kind, base64.b64encode(data).decode()]),
          file=log, flush=True)


def relay(client, server, log):
    peers = {client: ("c", server), server: ("s", client)}
    tail = b""
    while peers:
        ready, _, _ = select.select(list(peers), [], [], 120)
        if not ready:
            raise TimeoutError("idle scanner connection")
        for sock in ready:
            side, other = peers[sock]
            data = sock.recv(65536)
            if not data:
                record(log, side + "-eof")
                del peers[sock]
                other.shutdown(socket.SHUT_WR)
                continue
            record(log, side, data)
            if side == "c":
                if b"\x1bR" in tail + data:
                    record(log, "cancel")
                tail = data[-1:]
            other.sendall(data)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("name")
    parser.add_argument("--fake-port", type=int, required=True)
    parser.add_argument("--port", type=int, default=15492)
    parser.add_argument("--connections", type=int, default=0, help="0 until interrupted")
    args = parser.parse_args()
    if Path(args.name).name != args.name or not args.name.endswith(".jsonl"):
        parser.error("use a plain .jsonl filename")
    PRIVATE.mkdir(parents=True, exist_ok=True)
    with (PRIVATE / args.name).open("x") as log, socket.socket() as listener:
        listener.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
        listener.bind(("127.0.0.1", args.port))
        listener.listen()
        print("listening", listener.getsockname()[1], flush=True)
        count = 0
        while not args.connections or count < args.connections:
            client, _ = listener.accept()
            with client:
                record(log, "connect")
                try:
                    with socket.create_connection(("127.0.0.1", args.fake_port), 120) as server:
                        client.settimeout(120)
                        relay(client, server, log)
                except OSError as exc:
                    record(log, "error", str(exc).encode())
            count += 1


if __name__ == "__main__":
    main()
