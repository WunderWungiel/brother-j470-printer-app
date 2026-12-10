# SPDX-License-Identifier: GPL-3.0-or-later
"""A loopback SNMPv1 fake for scan-button registration tests."""
import argparse
import importlib.util
import json
from pathlib import Path
import socket


probe_path = Path(__file__).resolve().parents[2] / "tools" / "skey_probe.py"
spec = importlib.util.spec_from_file_location("skey_probe", probe_path)
skey = importlib.util.module_from_spec(spec)
spec.loader.exec_module(skey)


def response(request):
    entries = b"".join(skey.tlv(0x30, skey.ber_oid(oid) + skey.ber_str(value))
                       for oid, value in request["varbinds"])
    pdu = skey.ber_int(request["request_id"]) + skey.ber_int(0) + skey.ber_int(0)
    return skey.tlv(0x30, skey.ber_int(request["version"]) + skey.ber_str(request["community"])
                    + skey.tlv(0xA2, pdu + skey.tlv(0x30, entries)))


def log_entry(request):
    fields = [dict(item.split("=", 1) for item in value.decode("ascii").split(";") if item)
              for _, value in request["varbinds"]]
    return {"user": fields[0]["USER"].strip('"'), "host": fields[0]["HOST"],
            "funcs": [entry["FUNC"] for entry in fields]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--snmp-port", type=int, required=True)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--silent", action="store_true")
    args = parser.parse_args()
    with socket.socket(type=socket.SOCK_DGRAM) as sock, args.log.open("w", buffering=1) as log:
        sock.bind(("127.0.0.1", args.snmp_port))
        print(f"listening on 127.0.0.1:{sock.getsockname()[1]}", flush=True)
        while True:
            data, peer = sock.recvfrom(65507)
            request = skey.decode_message(data)
            if request["version"] != 0 or request["pdu"] != 0xA3:
                continue
            log.write(json.dumps(log_entry(request)) + "\n")
            if not args.silent:
                sock.sendto(response(request), peer)


if __name__ == "__main__":
    main()
