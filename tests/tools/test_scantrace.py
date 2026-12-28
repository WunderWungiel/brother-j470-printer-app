# SPDX-License-Identifier: GPL-3.0-or-later
import io
from pathlib import Path
import sys
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "tools"), str(ROOT / "tests/integration")]
import fake54921 as fake
import scandump
from rig.scan import proxy


class Peer:
    def __init__(self, *reads):
        self.reads = iter(reads)
        self.sent = bytearray()

    def recv(self, size):
        return next(self.reads, b"")

    def sendall(self, data):
        self.sent.extend(data)

    def shutdown(self, how):
        pass


class Trace(unittest.TestCase):
    def trace(self, *events):
        log = io.StringIO()
        for kind, data in [("connect", b""), *events, ("c-eof", b""), ("s-eof", b"")]:
            proxy.record(log, kind, data)
        log.seek(0)
        return scandump.read_trace(log)[0]

    def test_segmentation(self):
        q = b"\x1bQ\n\x80"
        stream = self.trace(("s", fake.GREETING_OK), ("c", q[:1]), ("c", q[1:] + q),
                            ("s", fake.Q_REPLY * 2))
        for parts in [(q + q,), (q, q), (q[:2], q[2:] + q)]:
            peer = Peer(*parts)
            self.assertTrue(fake.replay_conn(peer, stream, 0, strict=True))
            self.assertEqual(peer.sent, fake.GREETING_OK + fake.Q_REPLY * 2)
        for bad in [b"", q, q + q + q, q + b"\x1bD\n\x80"]:
            self.assertFalse(fake.replay_conn(Peer(bad), stream, 0, strict=True))

    def test_busy_empty_cancel(self):
        for events, data in [
            ([("s", fake.GREETING_BUSY)], b""),
            ([("c", b"\x1bI\n\x80"), ("s", fake.lease_reply(300, False))], b"\x1bI\n\x80"),
            ([("c", b"\x1b"), ("c", b"R"), ("cancel", b""), ("s", b"\x83")], b"\x1bR")
        ]:
            self.assertTrue(fake.replay_conn(Peer(data), self.trace(*events), 0, strict=True))

    def test_synthetic_source_selection(self):
        from types import SimpleNamespace
        peer = Peer(b"\x1bS\nFB\n\x80")
        with self.assertRaises(fake.ClientClosed):
            fake.synth_conn(peer, SimpleNamespace(greeting_delay_ms=0, busy=False, adf=0,
                                                  select_reply=0x80))
        self.assertEqual(peer.sent, fake.GREETING_OK + b"\x80")

    def test_incomplete(self):
        for events in [[], [("connect", b"")], [("connect", b""), ("error", b"reset")]]:
            log = io.StringIO()
            for event in events:
                proxy.record(log, *event)
            log.seek(0)
            with self.assertRaises(scandump.ScanError):
                scandump.read_trace(log)

    def test_complete_pages(self):
        x = b"\x1bX\nC=RLENGTH\nM=GRAY64\nA=0,0,3,1\n\x80"
        page = fake.row_chunk(1, b"abc") + fake.page_end(1)
        def check(data, expected):
            stream = self.trace(("s", fake.GREETING_OK), ("c", x), ("s", data))
            scandump.check_pages([stream], expected)
        check(page + b"\x80", 1)
        for data, count in [(page, 1), (page + b"\x80", 2), (page[:-10] + b"\x80", 1),
                            (page + b"\x80\x83", 1), (fake.page_end(1) + b"\x80", 1)]:
            with self.assertRaises(scandump.ScanError):
                check(data, count)

    def test_cancel_mid_chunk(self):
        chunk = fake.row_chunk(1, b"abc")
        stream = self.trace(("c", b"\x1bX\n\x80"), ("s", chunk[:9]),
                            ("c", b"\x1bR"), ("cancel", b""), ("s", chunk[9:] + b"\x83"))
        scandump.check_pages([stream], 0)
        self.assertEqual(scandump.decode_streams([stream]).pages[0].rows, [b"abc"])

    def test_raw_rows(self):
        chunk = fake.row_chunk(1, b"abc")
        for bad in [chunk[:-1], chunk + fake.page_end(1)[:-1]]:
            with self.assertRaises(scandump.ScanError):
                scandump._parse_chunks(scandump.Session(), bad, 0, None)
        sess = scandump.Session()
        scandump._parse_chunks(sess, chunk, 0, None)
        self.assertEqual(sess.pages[0].payloads, [b"abc"])
        self.assertEqual(sess.pages[0].rows, [b"abc"])

    def test_chart(self):
        for packed in [b"", b"a", b"aab", b"aaab" * 90, bytes(300), bytes(range(256))]:
            self.assertEqual(scandump.unpackbits(fake.packbits(packed)), packed)
        for mode, width, size in [("GRAY64", 48, 48), ("TEXT", 48, 6)]:
            x = scandump.parse_requests(
                f"\x1bX\nR=100,100\nM={mode}\nC=RLENGTH\nA=0,3,{width},203\n".encode()
                + b"\x80")[0]
            sess = scandump.Session()
            data = fake.chart_page(x, 1, 1 << 30) + fake.page_end(1) + b"\x80"
            self.assertEqual(scandump._parse_chunks(sess, data, 0, x), len(data))
            self.assertEqual({len(r) for r in sess.pages[0].rows}, {size})
            self.assertEqual(len(sess.pages[0].rows), 200)
            self.assertEqual({c[0] for c in sess.pages[0].chunks}, {0x40, 0x42})


if __name__ == "__main__":
    unittest.main()
