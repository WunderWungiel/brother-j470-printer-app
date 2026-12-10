# SPDX-License-Identifier: GPL-3.0-or-later
"""Tests for tools/skey_probe.py (scan-button registration + events).

Capture tests use fixtures/private/skey/buttons-all.pcap (gitignored,
produced by tools/rig/skey/capture.sh while the owner pressed File, E-mail,
OCR, Image in that order) and skip when it is absent. The synthetic tests
always run.
"""
import os
import sys
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import pcap  # noqa: E402
import skey_probe  # noqa: E402

CAP = os.path.join(ROOT, "fixtures", "private", "skey", "buttons-all.pcap")
HAVE_CAP = os.path.exists(CAP)


def synthetic_event(func="IMAGE", appnum=1, seq=7):
    text = (f'TYPE=BR;BUTTON=SCAN;USER="box";FUNC={func};HOST=10.0.0.2:54925;'
            f'APPNUM={appnum};P1=0;P2=0;P3=0;P4=0;REGID=123;SEQ={seq};').encode()
    return bytes([0x02, 0x00, len(text) + 5, 0x30]) + text


class TestBer(unittest.TestCase):
    def test_length_short_and_long(self):
        self.assertEqual(skey_probe.ber_len(5), b"\x05")
        self.assertEqual(skey_probe.ber_len(127), b"\x7f")
        self.assertEqual(skey_probe.ber_len(128), b"\x81\x80")
        self.assertEqual(skey_probe.ber_len(475), b"\x82\x01\xdb")

    def test_int(self):
        self.assertEqual(skey_probe.ber_int(0), b"\x02\x01\x00")
        self.assertEqual(skey_probe.ber_int(128), b"\x02\x02\x00\x80")
        self.assertEqual(skey_probe.ber_int(1234567), b"\x02\x03\x12\xd6\x87")

    def test_oid(self):
        self.assertEqual(skey_probe.ber_oid("1.3.6.1.4.1.2435"),
                         b"\x06\x07\x2b\x06\x01\x04\x01\x93\x03")

    def test_roundtrip(self):
        msg = skey_probe.build_registration("box", "10.0.0.2", request_id=99)
        d = skey_probe.decode_message(msg)
        self.assertEqual(d["community"], "internal")
        self.assertEqual(d["pdu"], 0xA3)
        self.assertEqual(d["request_id"], 99)
        self.assertEqual([o for o, _ in d["varbinds"]], [skey_probe.REG_OID] * 4)
        self.assertEqual(d["varbinds"][0][1],
                         b'TYPE=BR;BUTTON=SCAN;USER="box";FUNC=IMAGE;'
                         b'HOST=10.0.0.2:54925;APPNUM=1;DURATION=360;BRID=;')


class TestEvents(unittest.TestCase):
    def test_parse_synthetic(self):
        for func, button in (("IMAGE", "image"), ("OCR", "ocr"),
                             ("EMAIL", "email"), ("FILE", "file")):
            ev = skey_probe.parse_event(synthetic_event(func))
            self.assertEqual(ev["button"], button)
            self.assertEqual(ev["seq"], 7)
            self.assertEqual(ev["user"], "box")

    def test_parse_rejects_garbage(self):
        self.assertIsNone(skey_probe.parse_event(b""))
        self.assertIsNone(skey_probe.parse_event(b"\x02\x00\x10\x30hello"))
        self.assertIsNone(skey_probe.parse_event(synthetic_event("FAX")))

    def test_dedup(self):
        d = skey_probe.Dedup()
        self.assertTrue(d.fresh("1.2.3.4", 5000, 1))
        self.assertFalse(d.fresh("1.2.3.4", 5000, 1))
        self.assertTrue(d.fresh("1.2.3.4", 5001, 2))


@unittest.skipUnless(HAVE_CAP, "no fixtures/private/skey capture")
class TestCapture(unittest.TestCase):
    def test_registration_matches_brscan_skey(self):
        sets = [(s, p) for s, d, p in pcap.read_udp(CAP, 161)
                if d[1] == 161 and skey_probe.decode_message(p)["pdu"] == 0xA3]
        self.assertGreaterEqual(len(sets), 2)
        (ip, _), raw = sets[0]
        rid = skey_probe.decode_message(raw)["request_id"]
        self.assertEqual(skey_probe.build_registration("root", ip, request_id=rid), raw)

    def test_events_in_press_order(self):
        dd = skey_probe.Dedup()
        got = []
        for (sip, sp), _, p in pcap.read_udp(CAP, skey_probe.EVENT_PORT):
            ev = skey_probe.parse_event(p)
            self.assertIsNotNone(ev, p)
            if dd.fresh(sip, sp, ev["seq"]):
                got.append(ev["button"])
        self.assertEqual(got, ["file", "email", "ocr", "image"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
