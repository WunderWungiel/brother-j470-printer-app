# SPDX-License-Identifier: GPL-3.0-or-later
"""Minimal stdlib pcap reader with TCP stream reassembly (dev-only tool).

    read_tcp_streams(path, port=None) -> list[Stream]
    read_udp(path, port=None) -> list[(src, dst, payload)]   src/dst = (ip_str, port)

A Stream is one TCP connection. `.client` is the bytes the connecting side
sent, `.server` the bytes the other side sent, both in sequence order with
retransmissions dropped. `.events` keeps the interleaving: a list of
(direction, bytes) with direction 'c' or 's', merged in capture order.

Handles classic pcap (either byte order, µs or ns), link types Ethernet (1),
raw IPv4 (101/228), Linux cooked SLL (113) and SLL2 (276). IPv4 only.
"""
import struct
import sys


class PcapError(Exception):
    pass


class Stream:
    def __init__(self, client, server):
        self.client_addr = client
        self.server_addr = server
        self.client = bytearray()
        self.server = bytearray()
        self.events = []

    def __repr__(self):
        return (f"Stream({self.client_addr}->{self.server_addr} "
                f"c={len(self.client)} s={len(self.server)})")


def _packets(path):
    with open(path, "rb") as f:
        d = f.read()
    if len(d) < 24:
        raise PcapError("short file")
    magic = d[:4]
    if magic in (b"\xd4\xc3\xb2\xa1", b"\x4d\x3c\xb2\xa1"):
        e = "<"
    elif magic in (b"\xa1\xb2\xc3\xd4", b"\xa1\xb2\x3c\x4d"):
        e = ">"
    else:
        raise PcapError("not a classic pcap file (pcapng unsupported)")
    linktype = struct.unpack(e + "I", d[20:24])[0] & 0x0FFFFFFF
    p = 24
    while p + 16 <= len(d):
        _, _, incl, _ = struct.unpack(e + "IIII", d[p:p + 16])
        yield linktype, d[p + 16:p + 16 + incl]
        p += 16 + incl


def _ipv4(linktype, frame):
    if linktype == 1:
        off, et = 14, struct.unpack(">H", frame[12:14])[0]
        if et == 0x8100:
            off, et = 18, struct.unpack(">H", frame[16:18])[0]
    elif linktype == 113:
        off, et = 16, struct.unpack(">H", frame[14:16])[0]
    elif linktype == 276:
        off, et = 20, struct.unpack(">H", frame[0:2])[0]
    elif linktype in (101, 228):
        return frame
    else:
        raise PcapError(f"unsupported link type {linktype}")
    return frame[off:] if et == 0x0800 else None


def read_tcp_streams(path, port=None):
    conns = {}   # canonical key -> state
    order = []
    for lt, frame in _packets(path):
        ip = _ipv4(lt, frame)
        if not ip or len(ip) < 20 or ip[0] >> 4 != 4 or ip[9] != 6:
            continue
        ihl = (ip[0] & 15) * 4
        tot = struct.unpack(">H", ip[2:4])[0]
        src, dst = ip[12:16], ip[16:20]
        tcp = ip[ihl:tot]
        sp, dp, seq = struct.unpack(">HHI", tcp[:8])
        doff = (tcp[12] >> 4) * 4
        flags = tcp[13]
        payload = tcp[doff:]
        if port is not None and port not in (sp, dp):
            continue
        a, b = (src, sp), (dst, dp)
        key = (a, b) if (a, b) < (b, a) else (b, a)
        st = conns.get(key)
        syn, ack = flags & 0x02, flags & 0x10
        if st is None or (syn and not ack and st["done"]):
            if st is not None:
                order.append(st)
            if syn and not ack:
                client = a
            elif syn and ack:
                client = b
            else:  # mid-stream: guess the side using the higher port is the client
                client = a if sp > dp else b
            st = {"client": client, "next": {}, "done": False,
                  "s": Stream(_fmt(client), _fmt(b if client == a else a))}
            conns[key] = st
        dirn = "c" if a == st["client"] else "s"
        nxt = st["next"]
        if syn:
            nxt[dirn] = (seq + 1) & 0xFFFFFFFF
        if flags & 0x05:  # FIN or RST
            st["done"] = True
        if not payload:
            continue
        if dirn not in nxt:
            nxt[dirn] = seq
        # drop retransmitted bytes, keep any new tail
        skip = (nxt[dirn] - seq) & 0xFFFFFFFF
        if skip >= 0x80000000:
            raise PcapError(f"gap in {dirn} stream at seq {seq} (packet loss?)")
        if skip >= len(payload):
            continue
        data = payload[skip:]
        nxt[dirn] = (seq + len(payload)) & 0xFFFFFFFF
        s = st["s"]
        if dirn == "c":
            s.client += data
        else:
            s.server += data
        if s.events and s.events[-1][0] == dirn:
            s.events[-1][1].extend(data)
        else:
            s.events.append((dirn, bytearray(data)))
    order.extend(conns.values())
    out = []
    for st in order:
        s = st["s"]
        if s.client or s.server:
            s.client, s.server = bytes(s.client), bytes(s.server)
            s.events = [(d, bytes(b)) for d, b in s.events]
            out.append(s)
    return out


def read_udp(path, port=None):
    out = []
    for lt, frame in _packets(path):
        ip = _ipv4(lt, frame)
        if not ip or len(ip) < 20 or ip[0] >> 4 != 4 or ip[9] != 17:
            continue
        ihl = (ip[0] & 15) * 4
        tot = struct.unpack(">H", ip[2:4])[0]
        udp = ip[ihl:tot]
        sp, dp, ln = struct.unpack(">HHH", udp[:6])
        if port is not None and port not in (sp, dp):
            continue
        src = (".".join(map(str, ip[12:16])), sp)
        dst = (".".join(map(str, ip[16:20])), dp)
        out.append((src, dst, bytes(udp[8:ln])))
    return out


def _fmt(addr):
    ip, port = addr
    return ".".join(str(x) for x in ip) + f":{port}"


if __name__ == "__main__":
    for s in read_tcp_streams(sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else None):
        print(s)
