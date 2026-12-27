# SPDX-License-Identifier: GPL-3.0-or-later
"""The Windows scan profiles against what Brother's Windows drivers did.

    test_windows_scan.py [--shard K/N]

fixtures/private/re/scan/manifest.json (tools/rig/scan/manifest.py) lists scans
made by the real drivers: the bytes on the wire and the image Windows
delivered. Each trace is replayed, by fake54921.py, to `brj scan` and to the
service's eSCL interface. The replay checks every request byte and that the
whole dialogue is used; the test then compares every sample, the size, order
and number of the pages. Skips without the captures. With them, every file must
be there and match its checksum.

meson sets $BRJ, $BRJ_SERVICE, $BRJ_SCAN_FAKE and $PNGRAW.
"""
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from test_escl import JOBS, Service, stop  # noqa: E402

ROOT = HERE.parents[1]
FIXTURES = ROOT / "fixtures/private/re/scan"
MANIFEST = FIXTURES / "manifest.json"
FAKE = HERE / "fake54921.py"
SHARD = (0, 1)
PROFILE = {"wia": "windows-wia", "twain": "windows-twain"}
ESCL_MODE = {"color": "RGB24", "gray": "Grayscale8", "lineart": "BlackAndWhite1"}


def digest(pnm):
    """manifest.py's digest of a binary PNM."""
    head = re.match(rb"(P[456])\n(\d+) (\d+)\n(255\n)?", pnm)
    kind, w, h = (g.decode() for g in head.groups()[:3])
    return hashlib.sha256(f"{kind} {w} {h}\n".encode() + pnm[head.end():]).hexdigest()


def mm100(value, per_inch):
    return (value * 2540 * 2 + per_inch) // (2 * per_inch)


def area_mm100(case):
    """The scan area in 0.01 mm, or None for the whole source."""
    if case["api"] == "twain":
        size = case["frame_mil"]
        return size and [0, 0, mm100(size[0], 1000), mm100(size[1], 1000)]
    return case["area_px"] and [mm100(v, case["dpi"]) for v in case["area_px"]]


def region(case):
    """The area as an eSCL region in 1/300 in. None: whole source; False: the
    1/300 in grid cannot express it."""
    if case["api"] == "twain":
        size = case["frame_mil"]
        if not size:
            return None
        box, grid = [0, 0, *size], 1000
    else:
        if not case["area_px"]:
            return None
        box, grid = case["area_px"], case["dpi"]
    units = [round(v * 300 / grid) for v in box]
    back = [(mm100(u, 300) * grid * 2 + 2540) // (2 * 2540) for u in units]
    return units if back == box else False


class Replay:
    """fake54921.py serving one trace once."""

    def __init__(self, case, port=0, pages=None):
        self.p = subprocess.Popen(
            [sys.executable, "-I", FAKE, "--port", str(port), "trace",
             FIXTURES / case["trace"]["file"], "--pages", str(pages or len(case["pages"]))],
            stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        line = self.p.stdout.readline()
        if not line.startswith("listening"):
            raise AssertionError(self.p.stderr.read())
        self.port = int(line.split()[1])

    def finish(self):
        """'' once the client used the whole trace, else what went wrong."""
        try:
            _, err = self.p.communicate(timeout=20)
        except subprocess.TimeoutExpired:
            self.p.kill()
            return "the client did not use the whole trace: " + self.p.communicate()[1]
        return "" if self.p.returncode == 0 else err or f"exit {self.p.returncode}"


def cli(case, port, out, **changes):
    case = {**case, **changes}
    args = [os.environ["BRJ"], "scan", "--host", "127.0.0.1", "--port", str(port),
            "--profile", PROFILE[case["api"]], "--source", case["source"],
            "--mode", case["mode"], "--resolution", str(case["dpi"]),
            "--brightness", str(case["brightness"]), "--contrast", str(case["contrast"])]
    area = area_mm100(case)
    if area:
        args += ["--area", ",".join(f"{v / 100:.2f}" for v in area)]
    return subprocess.run([*args, "-o", str(out / "p%d.pnm")], capture_output=True, text=True,
                          timeout=120)


def check_cli(case):
    """None, or how `brj scan` differed from Windows."""
    with tempfile.TemporaryDirectory(prefix="brj-win-") as tmp:
        tmp = Path(tmp)
        if case.get("refused"):
            r = cli(case, 1, tmp)
            return None if r.returncode == 2 and "margin" in r.stderr else f"accepted: {r.stderr}"
        replay = Replay(case)
        r = cli(case, replay.port, tmp)
        wrong = replay.finish()
        if wrong or r.returncode:
            return wrong + r.stderr
        files = [tmp / f"p{i + 1}.pnm" for i in range(len(list(tmp.iterdir())))]
        got = [digest(f.read_bytes()) for f in files]
    return compare(case, got)


def compare(case, got):
    want = [p["pixels"] for p in case["pages"]]
    if len(got) != len(want):
        return f"{len(got)} pages, Windows {len(want)}"
    bad = [i + 1 for i, (a, b) in enumerate(zip(got, want)) if a != b]
    return f"pages {bad} differ" if bad else None


def settings(case):
    r = region(case)
    area = "" if r is None else (
        "<pwg:ScanRegions><pwg:ScanRegion><pwg:ContentRegionUnits>escl:ThreeHundredthsOfInches"
        "</pwg:ContentRegionUnits><pwg:XOffset>{}</pwg:XOffset><pwg:YOffset>{}</pwg:YOffset>"
        "<pwg:Width>{}</pwg:Width><pwg:Height>{}</pwg:Height></pwg:ScanRegion></pwg:ScanRegions>"
        .format(*r))
    return f"""<scan:ScanSettings xmlns:scan="http://schemas.hp.com/imaging/escl/2011/05/03"
        xmlns:pwg="http://www.pwg.org/schemas/2010/12/sm">{area}
      <pwg:InputSource>{'Feeder' if case['source'] == 'adf' else 'Platen'}</pwg:InputSource>
      <scan:ColorMode>{ESCL_MODE[case['mode']]}</scan:ColorMode>
      <scan:XResolution>{case['dpi']}</scan:XResolution>
      <scan:YResolution>{case['dpi']}</scan:YResolution>
      <scan:Brightness>{case['brightness']}</scan:Brightness>
      <scan:Contrast>{case['contrast']}</scan:Contrast>
      <pwg:DocumentFormat>image/png</pwg:DocumentFormat></scan:ScanSettings>""".encode()


def png_pnm(body, directory):
    path = directory / "page.png"
    path.write_bytes(body)
    return subprocess.run([os.environ["PNGRAW"], path], capture_output=True, check=True).stdout


def check_escl(service, case):
    """None, or how the service differed from Windows."""
    if case.get("refused"):
        status, _, body = service.request("POST", JOBS, settings(case))
        return None if status == 409 and b"margin" in body else f"POST {status} {body[:200]}"
    replay = Replay(case, service.fake_port)
    status, headers, body = service.request("POST", JOBS, settings(case))
    if status != 201:
        replay.p.kill()
        return f"POST {status} {body[:200]} {replay.finish()}"
    job, got = JOBS + "/" + headers["Location"].rsplit("/", 1)[1], []
    while True:
        status, _, body = service.request("GET", job + "/NextDocument")
        if status != 200:
            break
        got.append(digest(png_pnm(body, service.dir)))
    wrong = replay.finish()
    if status != 404:
        return f"after {len(got)} pages: {status} {wrong}"
    return wrong or compare(case, got)


@unittest.skipUnless(MANIFEST.exists(), "no Windows scan captures")
class WindowsScanTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        every = json.loads(MANIFEST.read_text())["cases"]
        cls.every = {c["name"]: c for c in every}
        cls.cases = every[SHARD[0]::SHARD[1]]

    def report(self, bad):
        self.assertFalse(bad, f"{len(bad)} cases differ:\n" + "\n".join(bad[:20]))

    def test_captures_are_complete(self):
        bad = []
        for case in self.cases:
            for f in [case["trace"], case["log"], *case.get("pages", [])]:
                path = FIXTURES / f["file"]
                if not path.exists() or hashlib.sha256(path.read_bytes()).hexdigest() != f["sha256"]:
                    bad.append(f["file"])
        self.report(bad)
        self.assertEqual({c["group"] for c in self.every.values()},
                         {"measured", "recorded", "heldout", "repeat"})

    def test_cli(self):
        with ThreadPoolExecutor(4) as pool:
            results = list(pool.map(check_cli, self.cases))
        self.report([f"{c['name']}: {r}" for c, r in zip(self.cases, results) if r])
        print(f"{len(self.cases)} scans identical through brj scan", file=sys.stderr)

    def test_escl(self):
        total = 0
        for api, profile in PROFILE.items():
            directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
            service = Service(directory)
            self.addCleanup(service.close)
            service.start_fake()  # picks the port
            service.start(BRJ_SCAN_PROFILE=profile)
            stop(service.fake)
            bad = []
            for case in self.cases:
                if case["api"] != api or region(case) is False:
                    continue
                total += 1
                wrong = check_escl(service, case)
                if wrong:
                    bad.append(f"{case['name']}: {wrong}")
            self.report(bad)
        print(f"{total} of {len(self.cases)} scans identical through eSCL; the rest have an "
              "area off the 1/300 in grid", file=sys.stderr)

    def test_negative_controls(self):
        """A wrong request, sample or page count must not pass."""
        case = self.every["m/w-g100-adf"]
        with tempfile.TemporaryDirectory() as tmp:
            replay = Replay(case)
            cli(case, replay.port, Path(tmp), contrast=51)
            self.assertIn("request differs", replay.finish())
        with tempfile.TemporaryDirectory() as tmp:
            replay = Replay(case)
            self.assertEqual(cli(case, replay.port, Path(tmp)).returncode, 0)
            self.assertEqual(replay.finish(), "")
            pages = [(Path(tmp) / f"p{i}.pnm").read_bytes() for i in (1, 2)]
        self.assertIsNone(compare(case, [digest(p) for p in pages]))
        one_off = pages[1][:-5000] + bytes([pages[1][-5000] ^ 1]) + pages[1][-4999:]
        self.assertEqual(compare(case, [digest(pages[0]), digest(one_off)]), "pages [2] differ")
        self.assertEqual(compare(case, [digest(pages[1]), digest(pages[0])]),
                         "pages [1, 2] differ")
        self.assertEqual(compare(case, [digest(pages[0])]), "1 pages, Windows 2")


if __name__ == "__main__":
    if "--shard" in sys.argv:
        at = sys.argv.index("--shard")
        k, n = sys.argv[at + 1].split("/")
        SHARD = (int(k), int(n))
        del sys.argv[at:at + 2]
    unittest.main(verbosity=2)
