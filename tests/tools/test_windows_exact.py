# SPDX-License-Identifier: GPL-3.0-or-later
"""Our encoder against streams captured from Brother's Windows driver.

Every capture has a status in tools/rig/print/windows/cases.py. Each status
is checked both ways: a case that got worse fails, and so does one that now
does better than its status says. Captures are private; without them only
the comparator's own tests run. WINDOWS_CAPTURES overrides their directory.
"""
import concurrent.futures
import json
import os
import subprocess
import sys
import tempfile
import unittest

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
sys.path.insert(0, os.path.join(ROOT, "tools", "rig", "print", "windows"))
import cases  # noqa: E402

CAPS = os.environ.get("WINDOWS_CAPTURES") or os.path.join(
    ROOT, "fixtures", "private", "win-vm", "captures")
BRJ, GENPWG, CMP = (os.environ.get(k) for k in ("BRJ", "GENPWG", "WINCMP"))
RECAP = "recap470"
SUITES = ("matrix", "review", "audit470", "verify470", "transfer470", RECAP,
          "enhance470", "transfer471", "custom470", "head470", "gdi470", "dither470",
          "random470", "transfer472")


# ---- a tiny stream, for the comparator's own tests --------------------------

ESC_BAR, ESC_AT = b"\x1b|\x01\0\x0c", b"\x1b@"


def header(user=b"", mode=0x40):
    return (user + b"R\x02\x01I" + bytes([mode]) +
            b"M\x08D\0N\x04\0N\x05\0P\x80\x01\xd1T\x01s\x01S" +
            bytes([68, 0, 68, 0, 68, 0, 72, 0]) + b"y\0US\x04\0\x02\x01\0\x51Y\0\0X")


def body(rows, end=b"\x0c"):
    out = b"I\x40F\x50\x41ivT\x32\x01"
    for r in rows:
        out += b"Z" if r is None else b"G" + len(r).to_bytes(2, "little") + r
    return out + b"F\x10\x20" + end


# Five bytes each: a sent row, an absent one, a sent row, a sent blank one.
ROWS = [b"\x21\x44\x03", None, b"\x40\x11\x22\x03", b"\x05"]


def job(*pages):
    return bytes(4608) + ESC_BAR + ESC_AT + b"".join(ESC_BAR + p for p in pages) + ESC_AT


def jpeg_job(blocks, end=b"G\0\0\xff"):
    esc = b"\x1b|\x02\0\x0c"
    head = (b"R\x03\x03q\x02\x02p\x10\0\x10\0I\x31D\xffN\x04\0N\x05\0T\x01s\x01S" +
            bytes([68, 0, 68, 0, 68, 0, 72, 0]) + b"h\x02y\0Y\0\0X\0\0")
    out = b"".join(b"G" + len(b).to_bytes(2, "little") + b"\0" + b for b in blocks)
    return bytes(4608) + esc + ESC_AT + esc + head + out + end + ESC_AT


@unittest.skipUnless(CMP, "WINCMP unset (run through meson test)")
class TestComparator(unittest.TestCase):
    def compare(self, win, ours, *flags):
        with tempfile.TemporaryDirectory(prefix="brj-wincmp-") as tmp:
            paths = []
            for name, data in (("win", win), ("ours", ours)):
                paths.append(os.path.join(tmp, name))
                with open(paths[-1], "wb") as f:
                    f.write(data)
            p = subprocess.run([CMP, *flags, *paths], capture_output=True, text=True)
        lines = [json.loads(line) for line in p.stdout.splitlines()]
        return p, lines

    def ok(self, *args):
        p, lines = self.compare(*args)
        self.assertEqual(p.returncode, 0, p.stderr)
        return lines[0], lines[1:]

    def differing(self, pages):
        return sum(ink["differ"] for pg in pages for ink in pg["inks"].values())

    def test_identical(self):
        j = job(header() + b"\0\0" + body(ROWS))
        summary, pages = self.ok(j, j)
        self.assertTrue(summary["equal"])
        self.assertTrue(summary["equal_except_4y"])
        self.assertIsNone(summary["first_difference"])
        self.assertEqual(pages[0]["inks"]["K"], {"win": 6, "ours": 6, "differ": 0})
        self.assertEqual(pages[0]["header"], {})
        self.assertTrue(pages[0]["passes_equal"] and pages[0]["d_equal"])

    def test_flip_finds_exactly_one_dot(self):
        j = job(header() + b"\0\0" + body(ROWS))
        _, pages = self.ok(j, j, "--flip")
        self.assertEqual(self.differing(pages), 1)

    def test_login_name_is_reported_apart(self):
        win = job(header(b"4Yuser\0") + b"\0\0" + body(ROWS))
        ours = job(header() + b"\0\0" + body(ROWS))
        summary, _ = self.ok(win, ours)
        self.assertFalse(summary["equal"])
        self.assertTrue(summary["equal_except_4y"])
        self.assertFalse(summary["ours_has_4y"])

    def test_our_own_login_name_is_an_error(self):
        j = job(header(b"4Yuser\0") + b"\0\0" + body(ROWS))
        summary, _ = self.ok(j, j)
        self.assertTrue(summary["ours_has_4y"])
        self.assertFalse(summary["equal_except_4y"])

    def test_same_dots_encoded_differently(self):
        other = list(ROWS)
        other[0] = b"\x01\x20\x44\x03"      # the zero run apart from the literal
        a = job(header() + b"\0\0" + body(ROWS))
        b = job(header() + b"\0\0" + body(other))
        summary, pages = self.ok(a, b)
        self.assertEqual(self.differing(pages), 0)
        self.assertFalse(summary["equal_except_4y"])

    def test_blank_row_forms_differ(self):
        a = job(header() + b"\0\0" + body(ROWS))
        b = job(header() + b"\0\0" + body(ROWS[:3] + [None]))
        summary, pages = self.ok(a, b)
        self.assertEqual(self.differing(pages), 0)
        self.assertFalse(summary["equal_except_4y"])
        self.assertFalse(pages[0]["rows_equal"])

    def test_page_terminator(self):
        a = job(header() + b"\0\0" + body(ROWS, b"t\x0c"), header() + b"\0\0" + body(ROWS))
        b = job(header() + b"\0\0" + body(ROWS), header() + b"\0\0" + body(ROWS))
        summary, pages = self.ok(a, b)
        self.assertFalse(summary["equal_except_4y"])
        self.assertFalse(pages[0]["commands_equal"])
        self.assertTrue(pages[1]["commands_equal"])

    def test_last_page_may_lack_a_form_feed(self):
        j = job(header() + b"\0\0" + body(ROWS, b"t\x0c"), header() + b"\0\0" + body(ROWS, b""))
        self.assertTrue(self.ok(j, j)[0]["equal"])

    def test_page_count(self):
        a = job(header() + b"\0\0" + body(ROWS))
        b = job(*[header() + b"\0\0" + body(ROWS)] * 2)
        summary, _ = self.ok(a, b)
        self.assertEqual(summary["pages"], [1, 2])

    def test_header_field(self):
        a = job(header() + b"\0\0" + body(ROWS))
        b = job(header().replace(b"T\x01", b"T\x03") + bytes(4610) + body(ROWS))
        _, pages = self.ok(a, b)
        self.assertEqual(pages[0]["header"], {"T": ["01", "03"], "padding": ["2", "4610"]})

    def test_custom_size_keeps_the_margins(self):
        custom = header().replace(b"s\x01S", b"s\xff\x62\x01S")
        j = job(custom + b"\0\0" + body(ROWS))
        k = job(custom.replace(b"\x62\x01S", b"\x53\x01S") + b"\0\0" + body(ROWS))
        _, pages = self.ok(j, k)
        self.assertEqual(pages[0]["header"], {"s": ["ff6201", "ff5301"]})

    def test_malformed_streams_are_rejected(self):
        good = job(header() + b"\0\0" + body(ROWS))
        bad = {
            "trailing": good + b"x",
            "truncated row": good[:-20],
            "unknown command": good.replace(b"F\x10\x20", b"?\x10\x20"),
            "short row": job(header() + b"\0\0" + body(ROWS + [b"\x02"])),
            "literal overrun": job(header() + b"\0\0" + body([b"\x60\x11"])),
            "empty": b"",
        }
        for what, data in bad.items():
            with self.subTest(what=what):
                p, _ = self.compare(good, data)
                self.assertEqual(p.returncode, 2, what)

    def test_jpeg_family(self):
        a, b = jpeg_job([b"\xff\xd8abc", b"def"]), jpeg_job([b"\xff\xd8ab", b"cdef"])
        summary, pages = self.ok(a, a)
        self.assertEqual((summary["family"], summary["equal"]), (["jpeg", "jpeg"], True))
        self.assertNotIn("inks", pages[0])
        summary, pages = self.ok(a, b)
        self.assertFalse(summary["equal_except_4y"])
        self.assertTrue(pages[0]["payload_equal"])
        self.assertFalse(pages[0]["blocks_equal"])
        self.assertEqual(self.compare(a, jpeg_job([b"\xff\xd8abc"], b""))[0].returncode, 2)

    def test_families_do_not_compare(self):
        a, b = jpeg_job([b"\xff\xd8abc"]), job(header() + b"\0\0" + body(ROWS))
        summary, pages = self.ok(a, b)
        self.assertEqual(summary["family"], ["jpeg", "dots"])
        self.assertEqual(pages, [])


# ---- captures ---------------------------------------------------------------

def present(suite):
    return os.path.isdir(os.path.join(CAPS, suite))


@unittest.skipUnless(any(map(present, SUITES)), "Windows captures absent")
class TestInventory(unittest.TestCase):
    def test_checksums(self):
        for suite in SUITES:
            if not present(suite):
                continue
            folder = os.path.join(CAPS, suite)
            with open(os.path.join(folder, "SHA256SUMS"), encoding="utf-8") as f:
                sums = dict(reversed(line.split()) for line in f if line.strip())
            for name, want in sums.items():
                with self.subTest(suite=suite, file=name):
                    self.assertEqual(cases.sha256(os.path.join(folder, name.lstrip("*"))), want)

    def test_every_capture_has_a_case(self):
        for suite in filter(present, SUITES):
            files = {f[:-4] for f in os.listdir(os.path.join(CAPS, suite)) if f.endswith(".prn")}
            if suite == "gdi470":
                continue
            again = set(cases.RECAPTURED) if suite == RECAP else set()
            self.assertEqual(files, set(cases.CASES[suite]) | again, suite)

    def test_requests_are_the_recorded_ones(self):
        for suite, name, request, _, _ in cases.all_cases():
            path = os.path.join(CAPS, suite, name + ".txt")
            if not os.path.exists(path):
                continue
            with self.subTest(case=f"{suite}/{name}"), open(path, encoding="utf-8") as f:
                geometry, recorded = f.read().splitlines()[:2]
                self.assertEqual(recorded.split("=", 1)[1].split()[1:], request.split())
                args = cases.generator_args(request)
                if args:
                    g = dict(kv.split("=") for kv in geometry.split())
                    size = [int(g["W"]), int(g["H"])]
                    offset = [int(v) for v in g["off"].split(",")]
                    if args[-1] == "turn":
                        size.reverse()
                    self.assertEqual([int(v) for v in args[2:6]], size + offset)

    @unittest.skipUnless(present("dither470"), "no dither controls")
    def test_dither_controls(self):
        for name, (request, _, _) in cases.CASES["dither470"].items():
            with self.subTest(case=name):
                with open(os.path.join(CAPS, "dither470", name + ".dm"), "rb") as f:
                    dm = f.read()
                self.assertEqual(dm[0x23b if "p23b" in request else 0x23a], 1)
                self.assertEqual(dm[0x740], int("p740=00" not in request))
        def digest(name):
            return cases.sha256(os.path.join(CAPS, "dither470", name + ".prn"))

        self.assertEqual(digest("d-restored"), digest("d-reset"))
        for key in ("N0", "N1"):
            self.assertEqual(digest("dh-" + key), digest("dh-off"))
        for mode in ("normal", "draft"):
            on = "dh-" + mode
            off = "dh-off" if mode == "normal" else "dh-draft-off"
            self.assertNotEqual(digest(on), digest(off))

    @unittest.skipUnless(present("head470"), "no head controls")
    def test_head_controls(self):
        def digest(name):
            return cases.sha256(os.path.join(CAPS, "head470", name + ".prn"))

        def devmode(name):
            with open(os.path.join(CAPS, "head470", name + ".dm"), "rb") as f:
                return f.read()

        for mode in ("normal", "draft", "photo", "gloss"):
            with self.subTest(mode=mode):
                on = devmode("h-" + mode)
                off = devmode("off-" + mode)
                self.assertEqual(on, devmode("baseline-" + mode))
                self.assertEqual((on[0x740], off[0x740]), (1, 0))
                # Only the checksum and the nozzle switch may differ.
                self.assertEqual(on[:0xe4] + on[0xe8:0x740] + on[0x741:],
                                 off[:0xe4] + off[0xe8:0x740] + off[0x741:])
                corrected = digest("h-" + mode)
                self.assertNotEqual(corrected, digest("baseline-" + mode))
                self.assertEqual(corrected == digest("off-" + mode), mode in ("photo", "gloss"))
        self.assertEqual(digest("restored"), digest("baseline-normal"))
        self.assertEqual(digest("off-draft"), digest("baseline-draft"))
        for key in ("N0", "N1"):
            self.assertEqual(digest("missing-" + key), digest("off-normal"))

    @unittest.skipUnless(CMP and (present("head470") or present("dither470")),
                         "no head controls or comparator")
    def test_single_nozzle_changes_only_black(self):
        # Only black nozzle 96 was strengthened in the probe.
        for suite, base, probe in (("head470", "baseline-normal", "h-probe"),
                                   ("dither470", "d-reset", "dh-probe")):
            if not present(suite):
                continue
            with self.subTest(suite=suite):
                folder = os.path.join(CAPS, suite)
                _, pages = compare(os.path.join(folder, base + ".prn"),
                                   os.path.join(folder, probe + ".prn"))
                changed = [k for k, ink in pages[0]["inks"].items() if ink["differ"]]
                self.assertEqual(changed, ["K"])

    @unittest.skipUnless(present(RECAP), "no recaptured suite")
    def test_recaptured_jobs_equal_the_first_ones(self):
        for name, (request, _, _) in cases.RECAPTURED.items():
            with self.subTest(case=name):
                self.assertEqual(cases.sha256(os.path.join(CAPS, RECAP, name + ".prn")),
                                 cases.sha256(os.path.join(CAPS, "review", name + ".prn")))
                with open(os.path.join(CAPS, RECAP, name + ".txt"), encoding="utf-8") as f:
                    self.assertEqual(f.read().splitlines()[1], f"request={name} {request}")


class GateError(Exception):
    """The encoder did not run with exactly the requested settings."""


def encode(request, out, head=None):
    page = cases.gdi_page(request)
    source = os.path.join(CAPS, "gdi470", page) if page else "/dev/stdin"
    gen = None if page else subprocess.Popen(
        [GENPWG, "/dev/stdout", *cases.generator_args(request)], stdout=subprocess.PIPE)
    opts = [a for o in cases.encoder_options(request) for a in ("-o", o)]
    if head:
        opts.extend(["-o", "head=" + head])
    env = dict(os.environ, BRJ_HEAD_DATA="off")
    p = subprocess.run([BRJ, "hbp", source, out, *opts], stdin=gen.stdout if gen else None,
                       env=env, capture_output=True, text=True)
    if gen:
        gen.stdout.close()
        gen.wait()
    if p.returncode or p.stderr:
        raise GateError(p.stderr.strip() or f"exit {p.returncode}")


def compare(win, ours):
    p = subprocess.run([CMP, win, ours], capture_output=True, text=True)
    if p.returncode:
        raise RuntimeError(p.stderr.strip() or f"comparator exit {p.returncode}")
    lines = [json.loads(line) for line in p.stdout.splitlines()]
    return lines[0], lines[1:]


def measure(suite, name, request):
    """(status reached or None, one-line description)"""
    win = os.path.join(CAPS, suite, name + ".prn")
    with tempfile.TemporaryDirectory(prefix="brj-win-") as tmp:
        ours = os.path.join(tmp, "o.hbp")
        head = cases.head_file(suite, name)
        encode(request, ours, os.path.join(CAPS, suite, head) if head else None)
        job_, pages = compare(win, ours)
    if job_["ours_has_4y"]:
        raise AssertionError("our stream carries a 4Y field")
    count, want = job_["pages"], sum(1 for _ in pages)
    dots = (count[0] == count[1] == want and job_["family"] == ["dots", "dots"] and
            all(p["passes_equal"] and p["blank"][0] == p["blank"][1] and
                not any(i["differ"] for i in p["inks"].values()) for p in pages))
    if job_["equal"]:
        reached = "exact"
    elif job_["equal_except_4y"]:
        reached = "except-4Y"
    else:
        reached = "dots" if dots else None
    if reached in ("exact", "except-4Y") and job_["family"][0] == "dots":
        assert dots and all(p["d_equal"] and p["commands_equal"] and p["rows_equal"]
                            for p in pages), "equal bytes but unequal pages"
    detail = f"pages {count}"
    for p in pages:
        d = {k: v["differ"] for k, v in p.get("inks", {}).items() if v["differ"]}
        flags = [k for k in ("passes_equal", "d_equal", "commands_equal", "rows_equal")
                 if k in p and not p[k]]
        detail += f" | p{p['page']} differ {d} header {p['header']} not {flags}"
    return reached, detail


def check(case):
    """None, or why the case does not have the status it is listed with."""
    suite, name, request, status, _ = case
    try:
        if status == "observational" or (cases.generator_args(request) is None and
                                         not cases.gdi_page(request)):
            win = os.path.join(CAPS, suite, name + ".prn")
            compare(win, win)          # it must still parse
            return None
        try:
            reached, detail = measure(suite, name, request)
        except GateError as e:
            return None if status == "unsupported" else f"encoder: {e}"
    except (RuntimeError, AssertionError, OSError) as e:
        return str(e)
    if status == "unsupported":
        return f"the encoder now accepts this; reclassify it (reached {reached}: {detail})"
    if reached != (None if status == "todo" else status):
        return f"listed as {status}, reached {reached or 'todo'}: {detail}"
    return None


@unittest.skipUnless(any(map(present, SUITES)), "Windows captures absent")
@unittest.skipUnless(BRJ and GENPWG and CMP, "tools unset (run through meson test)")
class TestCaptures(unittest.TestCase):
    def test_every_case_has_its_status(self):
        only = os.environ.get("WINDOWS_CASES")       # comma-separated, for development
        todo = [c for c in cases.all_cases()
                if present(c[0]) and (not only or c[1] in only.split(","))]
        if not present("gdi470"):
            todo = [case for case in todo if not cases.gdi_page(case[2])]
        with concurrent.futures.ThreadPoolExecutor(os.cpu_count() or 4) as ex:
            for case, problem in zip(todo, ex.map(check, todo)):
                with self.subTest(case=f"{case[0]}/{case[1]}"):
                    self.assertIsNone(problem)


if __name__ == "__main__":
    unittest.main(verbosity=2)
