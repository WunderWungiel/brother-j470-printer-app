#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Brother scan-to-PC button probe (dev-only, stdlib only, no Brother code).

    skey_probe.py --host BRWxxxxxxxxxxxx.local --name <LCD name>

Registers this host for the four panel functions (Image, OCR, E-mail, File)
with one SNMPv1 SetRequest, re-registers every --interval seconds (the
registration lives DURATION=360 s), listens on UDP 54925 and prints one JSON
line per button press:

    {"button": "image|ocr|email|file", "raw": "<hex>"}

The device sends every event twice (~2 s apart, same source port and SEQ)
and expects no reply; duplicates are dropped. See docs/protocol/buttons.md.
"""
import argparse
import json
import os
import socket
import sys
import time

REG_OID = "1.3.6.1.4.1.2435.2.3.9.2.11.1.1.0"
EVENT_PORT = 54925
COMMUNITY = "internal"
DURATION = 360
# Order and APPNUMs as brscan-skey 0.3.6 sends them.
FUNCS = (("IMAGE", 1), ("OCR", 3), ("EMAIL", 2), ("FILE", 5))
BUTTONS = {"IMAGE": "image", "OCR": "ocr", "EMAIL": "email", "FILE": "file"}

# ---- BER (just what SNMPv1 needs) ----


def ber_len(n):
    if n < 0x80:
        return bytes([n])
    b = n.to_bytes((n.bit_length() + 7) // 8, "big")
    return bytes([0x80 | len(b)]) + b


def tlv(tag, body):
    return bytes([tag]) + ber_len(len(body)) + body


def ber_int(v):
    n = max(1, (v.bit_length() + 8) // 8)   # room for the sign bit
    return tlv(0x02, v.to_bytes(n, "big", signed=True))


def ber_str(s):
    return tlv(0x04, s if isinstance(s, bytes) else s.encode())


def ber_oid(dotted):
    parts = [int(x) for x in dotted.split(".")]
    out = bytearray([40 * parts[0] + parts[1]])
    for p in parts[2:]:
        chunk = [p & 0x7F]
        p >>= 7
        while p:
            chunk.append(0x80 | (p & 0x7F))
            p >>= 7
        out += bytes(reversed(chunk))
    return tlv(0x06, bytes(out))


def _read_tlv(buf, i):
    tag = buf[i]
    ln = buf[i + 1]
    i += 2
    if ln & 0x80:
        k = ln & 0x7F
        ln = int.from_bytes(buf[i:i + k], "big")
        i += k
    return tag, buf[i:i + ln], i + ln


def _oid_str(b):
    parts = [b[0] // 40, b[0] % 40]
    v = 0
    for c in b[1:]:
        v = (v << 7) | (c & 0x7F)
        if not c & 0x80:
            parts.append(v)
            v = 0
    return ".".join(map(str, parts))


def decode_message(buf):
    """Decode an SNMPv1 message -> dict(version, community, pdu, request_id,
    error_status, error_index, varbinds=[(oid, value_bytes_or_None)])."""
    tag, msg, _ = _read_tlv(buf, 0)
    if tag != 0x30:
        raise ValueError("not an SNMP message")
    _, ver, i = _read_tlv(msg, 0)
    _, comm, i = _read_tlv(msg, i)
    pdu, body, _ = _read_tlv(msg, i)
    fields = []
    j = 0
    for _ in range(3):
        _, v, j = _read_tlv(body, j)
        fields.append(int.from_bytes(v, "big", signed=True))
    _, vbl, _ = _read_tlv(body, j)
    vbs = []
    k = 0
    while k < len(vbl):
        _, vb, k = _read_tlv(vbl, k)
        _, oid, m = _read_tlv(vb, 0)
        vtag, val, _ = _read_tlv(vb, m)
        vbs.append((_oid_str(oid), val if vtag == 0x04 else None))
    return {"version": int.from_bytes(ver, "big"), "community": comm.decode(),
            "pdu": pdu, "request_id": fields[0], "error_status": fields[1],
            "error_index": fields[2], "varbinds": vbs}


def registration_value(user, host_ip, func, appnum, duration=DURATION):
    return (f'TYPE=BR;BUTTON=SCAN;USER="{user}";FUNC={func};'
            f'HOST={host_ip}:{EVENT_PORT};APPNUM={appnum};'
            f'DURATION={duration};BRID=;').encode()


def build_registration(user, host_ip, request_id, community=COMMUNITY,
                       duration=DURATION):
    """One SNMPv1 SetRequest with a varbind per panel function."""
    vbs = b"".join(
        tlv(0x30, ber_oid(REG_OID) +
            ber_str(registration_value(user, host_ip, f, n, duration)))
        for f, n in FUNCS)
    pdu = tlv(0xA3, ber_int(request_id) + ber_int(0) + ber_int(0) + tlv(0x30, vbs))
    return tlv(0x30, ber_int(0) + ber_str(community) + pdu)


# ---- events ----


def parse_event(payload):
    """Parse a 54925 datagram -> dict, or None if it is not a button event.

    Layout: 02 00 <len> 30 then ASCII 'KEY=VALUE;...'."""
    if len(payload) < 5 or payload[0] != 0x02 or payload[3] != 0x30:
        return None
    try:
        text = payload[4:].decode("ascii")
    except UnicodeDecodeError:
        return None
    kv = {}
    for item in text.split(";"):
        if "=" in item:
            k, v = item.split("=", 1)
            kv[k] = v.strip('"')
    if kv.get("TYPE") != "BR" or kv.get("BUTTON") != "SCAN":
        return None
    button = BUTTONS.get(kv.get("FUNC", ""))
    if button is None:
        return None
    try:
        seq = int(kv.get("SEQ", "-1"))
    except ValueError:
        seq = -1
    return {"button": button, "user": kv.get("USER", ""), "seq": seq, "fields": kv}


class Dedup:
    """Drops the device's repeat of an event (same source and SEQ)."""

    def __init__(self, keep=64):
        self.seen = []
        self.keep = keep

    def fresh(self, ip, port, seq):
        key = (ip, port, seq)
        if key in self.seen:
            return False
        self.seen = (self.seen + [key])[-self.keep:]
        return True


# ---- live ----


def local_ip_towards(ip):
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        s.connect((ip, 161))
        return s.getsockname()[0]
    finally:
        s.close()


def register(dev_ip, name, my_ip, community, request_id):
    msg = build_registration(name, my_ip, request_id, community)
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.settimeout(3)
    try:
        for _ in range(3):
            s.sendto(msg, (dev_ip, 161))
            try:
                resp, _ = s.recvfrom(4096)
            except socket.timeout:
                continue
            d = decode_message(resp)
            if d["request_id"] == request_id:
                return d["error_status"]
        return None
    finally:
        s.close()


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    host = os.environ.get("BRJ_DEVICE_HOST")
    ap.add_argument("--host", default=host, required=not host,
                    help="printer hostname (default $BRJ_DEVICE_HOST)")
    ap.add_argument("--name", required=True, help="name shown on the LCD")
    ap.add_argument("--community", default=COMMUNITY)
    ap.add_argument("--interval", type=int, default=300,
                    help="re-registration period, s (< DURATION=360)")
    a = ap.parse_args(argv)

    try:
        dev_ip = socket.gethostbyname(a.host)
    except OSError as e:
        sys.exit(f"cannot resolve {a.host}: {e} (is nss-mdns set up?)")
    my_ip = local_ip_towards(dev_ip)

    ls = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    ls.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    try:
        ls.bind(("0.0.0.0", EVENT_PORT))
    except OSError as e:
        sys.exit(f"cannot bind UDP {EVENT_PORT}: {e} (is brscan-skey running?)")

    dd = Dedup()
    rid = int(time.time()) & 0x7FFFFFFF
    next_reg = 0.0
    while True:
        now = time.monotonic()
        if now >= next_reg:
            rid = (rid + 1) & 0x7FFFFFFF
            st = register(dev_ip, a.name, my_ip, a.community, rid)
            print(f"register {a.name}@{my_ip} -> {dev_ip}: "
                  f"{'no reply' if st is None else 'error-status %d' % st}",
                  file=sys.stderr, flush=True)
            next_reg = now + (a.interval if st == 0 else 10)
        ls.settimeout(max(0.1, next_reg - time.monotonic()))
        try:
            data, (sip, sport) = ls.recvfrom(4096)
        except socket.timeout:
            continue
        ev = parse_event(data)
        if ev is None:
            print(f"ignored {len(data)} B from {sip}:{sport}: {data.hex()}",
                  file=sys.stderr, flush=True)
            continue
        if dd.fresh(sip, sport, ev["seq"]):
            print(json.dumps({"button": ev["button"], "raw": data.hex()}), flush=True)


if __name__ == "__main__":
    try:
        main()
    except KeyboardInterrupt:
        pass
