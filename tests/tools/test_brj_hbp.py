# SPDX-License-Identifier: GPL-3.0-or-later
"""File publication through the brj hbp CLI."""

import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import unittest

BRJ = os.environ["BRJ"]
MKPWG = os.environ["MKPWG"]
HBPDUMP = Path(__file__).resolve().parents[2] / "tools" / "hbpdump.py"
SENTINEL = b"previous output\n"


class TestHbpOutput(unittest.TestCase):
    def setUp(self):
        work = tempfile.TemporaryDirectory(prefix="brj-hbp-")
        self.addCleanup(work.cleanup)
        self.root = Path(work.name)
        self.input = self.root / "input.pwg"
        self.output = self.root / "output.hbp"

    def make_page(self):
        subprocess.run([MKPWG, self.input], check=True, timeout=30)

    def encode(self, **kwargs):
        return subprocess.run(
            [BRJ, "hbp", self.input.name, self.output.name],
            cwd=self.root, env={**os.environ, "TMPDIR": str(self.root)},
            capture_output=True, text=True, timeout=30, **kwargs,
        )

    def assert_one_page(self):
        result = subprocess.run(
            [sys.executable, "-I", HBPDUMP, "--strict", "--json", self.output],
            capture_output=True, text=True, timeout=30,
        )
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(len(json.loads(result.stdout)["pages"]), 1)

    def assert_entries(self, *expected):
        self.assertEqual({p.name for p in self.root.iterdir()}, set(expected))

    def test_empty_stream_preserves_destination(self):
        self.input.write_bytes(b"RaS2")
        self.output.write_bytes(SENTINEL)
        result = self.encode()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("no pages", result.stderr)
        self.assert_entries(self.input.name, self.output.name)
        self.assertEqual(self.output.read_bytes(), SENTINEL)

    def test_empty_stream_leaves_destination_missing(self):
        self.input.write_bytes(b"RaS2")
        result = self.encode()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("no pages", result.stderr)
        self.assert_entries(self.input.name)

    def test_success_replaces_regular_file_and_preserves_mode(self):
        self.make_page()
        self.output.write_bytes(SENTINEL)
        self.output.chmod(0o600)
        old_inode = self.root / "old.hbp"
        os.link(self.output, old_inode)

        result = self.encode(umask=0o777)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_one_page()
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o600)
        self.assertNotEqual(self.output.stat().st_ino, old_inode.stat().st_ino)
        self.assertEqual(old_inode.read_bytes(), SENTINEL)
        self.assert_entries(self.input.name, self.output.name, old_inode.name)

    def test_success_creates_destination_subject_to_umask(self):
        self.make_page()
        result = self.encode(umask=0o027)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assert_one_page()
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o640)
        self.assert_entries(self.input.name, self.output.name)

    def test_directory_destination_is_rejected(self):
        self.make_page()
        self.output.mkdir()
        result = self.encode()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(self.output.name, result.stderr)
        self.assertTrue(self.output.is_dir())
        self.assert_entries(self.input.name, self.output.name)

    def test_symlink_destination_is_rejected(self):
        self.make_page()
        target = self.root / "target.hbp"
        target.write_bytes(SENTINEL)
        self.output.symlink_to(target.name)
        result = self.encode()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn("symbolic link", result.stderr)
        self.assertTrue(self.output.is_symlink())
        self.assertEqual(target.read_bytes(), SENTINEL)
        self.assert_entries(self.input.name, self.output.name, target.name)

    def test_fifo_destination_is_rejected(self):
        self.input.write_bytes(b"RaS2")
        os.mkfifo(self.output)
        # A reader lets the old CLI open the FIFO without hanging in open().
        reader = os.open(self.output, os.O_RDONLY | os.O_NONBLOCK)
        try:
            result = self.encode()
            self.assertEqual(result.returncode, 1, result.stderr)
            self.assertIn("regular file", result.stderr)
            self.assertEqual(os.read(reader, 1), b"")
        finally:
            os.close(reader)
        self.assertTrue(self.output.is_fifo())
        self.assert_entries(self.input.name, self.output.name)

    def test_unwritable_regular_destination_is_rejected(self):
        self.make_page()
        self.output.write_bytes(SENTINEL)
        self.output.chmod(0o400)
        if os.access(self.output, os.W_OK):
            self.skipTest("requires a user without write access to mode 0400")

        result = self.encode()
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertIn(self.output.name, result.stderr)
        self.assertEqual(self.output.read_bytes(), SENTINEL)
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o400)
        self.assert_entries(self.input.name, self.output.name)


if __name__ == "__main__":
    unittest.main(verbosity=2)
