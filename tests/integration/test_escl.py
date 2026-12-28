# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise the service over HTTP with a synthetic Brother scanner."""
import contextlib
import http.client
import os
from pathlib import Path
import re
import shutil
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from urllib.parse import urlsplit


CAPS = "/eSCL/ScannerCapabilities"
STATUS = "/eSCL/ScannerStatus"
JOBS = "/eSCL/ScanJobs"
PNG = b"\x89PNG\r\n\x1a\n"


def settings(source="Platen", mime="image/png"):
    return f"""<scan:ScanSettings
        xmlns:scan="http://schemas.hp.com/imaging/escl/2011/05/03"
        xmlns:pwg="http://www.pwg.org/schemas/2010/12/sm">
      <pwg:InputSource>{source}</pwg:InputSource>
      <scan:ColorMode>Grayscale8</scan:ColorMode>
      <scan:XResolution>300</scan:XResolution>
      <scan:YResolution>300</scan:YResolution>
      <pwg:DocumentFormat>{mime}</pwg:DocumentFormat>
    </scan:ScanSettings>""".encode()


used_ports = set()


def free_port():
    # Never the same port twice: the kernel may offer an unbound one again.
    while True:
        with socket.socket() as sock:
            sock.bind(("127.0.0.1", 0))
            port = sock.getsockname()[1]
        if port not in used_ports:
            used_ports.add(port)
            return port


def wait_for(check, seconds):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if result := check():
            return result
        time.sleep(0.05)
    raise AssertionError("timed out waiting for " + check.__name__)


def stop(process):
    if process is not None and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=15)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


class Service:
    def __init__(self, directory):
        self.dir = directory
        self.fake_port = 0  # the fake picks one, then keeps it across restarts
        self.port = free_port()
        self.ipp_port = free_port()
        self.device_ipp_port = free_port()
        self.spool = self.dir / "spool" / "escl"
        self.fake_log = self.dir / "fake.log"
        self.log = self.dir / "service.log"
        self.fake = self.server = None

    def start_fake(self, *args):
        stop(self.fake)
        with self.fake_log.open("wb") as log:
            self.fake = subprocess.Popen(
                [sys.executable, "-I", os.environ["BRJ_SCAN_FAKE"],
                 "--port", str(self.fake_port), "synth", *args],
                stdout=log, stderr=subprocess.STDOUT)

        def listening():
            if self.fake.poll() is not None:
                raise AssertionError("fake scanner exited: " + self.fake_log.read_text())
            return re.search(r"^listening (\d+)$", self.fake_log.read_text(), re.M)

        self.fake_port = int(wait_for(listening, 5)[1])

    def start(self, scanner=True, **overrides):
        env = dict(os.environ, TMPDIR=str(self.dir), SNAP_COMMON=str(self.dir),
                   BRJ_DEVICE_HOST="127.0.0.1",
                   BRJ_DEVICE_IPP_PORT=str(self.device_ipp_port),
                   BRJ_DEVICE_SCAN_PORT=str(self.fake_port),
                   BRJ_ESCL_PORT=str(self.port), BRJ_LISTEN_PORT=str(self.ipp_port),
                   BRJ_STATE_DIR=str(self.dir / "state"), BRJ_SPOOL_DIR=str(self.spool.parent),
                   BRJ_ESCL="on", BRJ_BUTTONS="off")
        env.update(overrides)
        self.server = subprocess.Popen(
            [os.environ["BRJ_SERVICE"], "server", "-o", "log-level=debug",
             "-o", f"log-file={self.log}"], env=env)
        port, path = (self.port, CAPS) if scanner else (self.ipp_port, "/")

        def ready():
            if self.server.poll() is not None:
                raise AssertionError(f"service exited {self.server.returncode}")
            try:
                return self.request("GET", path, port=port)[0] == 200
            except OSError:
                return False

        wait_for(ready, 5)

    @staticmethod
    def read(conn):
        response = conn.getresponse()
        return response.status, response.headers, response.read()

    def request(self, method, path, body=None, headers=None, *, port=None):
        with contextlib.closing(http.client.HTTPConnection(
                "127.0.0.1", port or self.port, timeout=30)) as conn:
            conn.request(method, path, body, headers or {})
            return self.read(conn)

    def close(self):
        stop(self.server)
        stop(self.fake)


class EsclServiceTest(unittest.TestCase):
    def setUp(self):
        directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.s = Service(directory)
        self.addCleanup(self.s.close)

    def start(self, *fake_args, **env):
        self.s.start_fake(*fake_args)
        self.s.start(**env)

    def post(self, source="Platen", mime="image/png", headers=None):
        return self.s.request("POST", JOBS, settings(source, mime),
                              {"Content-Type": "text/xml", **(headers or {})})

    def start_job(self, source="Platen", mime="image/png"):
        status, headers, body = self.post(source, mime, {"Host": f"localhost:{self.s.port}"})
        self.assertEqual(status, 201, body)
        location = urlsplit(headers["Location"])
        self.assertEqual(location.netloc, f"localhost:{self.s.port}")
        self.assertRegex(location.path, r"^/eSCL/ScanJobs/[0-9a-f-]{36}$")
        return location.path

    def next_document(self, job):
        return self.s.request("GET", job + "/NextDocument")

    def test_caps(self):
        self.start()
        status, headers, body = self.s.request("GET", CAPS)
        self.assertEqual(status, 200)
        self.assertEqual(headers["Content-Type"], "text/xml")
        self.assertIn(b"<scan:Platen>", body)
        self.assertIn(b"<scan:Adf>", body)
        self.assertIn(f"http://localhost:{self.s.ipp_port}/".encode(), body)

    def test_status_feeder(self):
        self.start("--adf", "2")
        self.assertIn(b"ScannerAdfLoaded", self.s.request("GET", STATUS)[2])
        self.s.start_fake()
        wait_for(lambda: b"ScannerAdfEmpty" in self.s.request("GET", STATUS)[2], 8)

    def check_glass(self, mime, signature):
        self.start()
        job = self.start_job(mime=mime)
        status, headers, body = self.next_document(job)
        self.assertEqual(status, 200)
        self.assertEqual(headers["Content-Type"], mime)
        self.assertEqual(int(headers["Content-Length"]), len(body))
        self.assertTrue(body.startswith(signature))
        self.assertEqual(self.next_document(job)[0], 404)
        self.assertEqual(self.s.request("DELETE", job)[0], 200)

    def test_glass_png(self):
        self.check_glass("image/png", PNG)

    def test_glass_jpeg(self):
        self.check_glass("image/jpeg", b"\xff\xd8")

    def test_feeder_three_pages(self):
        self.start("--adf", "3")
        job = self.start_job("Feeder")
        for _ in range(3):
            status, _, body = self.next_document(job)
            self.assertEqual(status, 200)
            self.assertTrue(body.startswith(PNG))
        self.assertEqual(self.next_document(job)[0], 404)

    def test_feeder_empty(self):
        self.start()
        self.assertEqual(self.post("Feeder")[0], 409)
        self.assertIn(b"ScannerAdfEmpty", self.s.request("GET", STATUS)[2])
        # The refused request leaves no job behind, and reloading the feeder
        # needs no service restart.
        self.assertEqual(list(self.s.spool.iterdir()), [])
        self.s.start_fake("--adf", "1", "--rows", "20")
        job = self.start_job("Feeder")
        status, _, body = self.next_document(job)
        self.assertEqual(status, 200)
        self.assertTrue(body.startswith(PNG))
        self.assertEqual(self.next_document(job)[0], 404)
        self.assertIn(b"ScannerAdfLoaded", self.s.request("GET", STATUS)[2])

    def test_wia_feeder_empty(self):
        # With this profile the scanner says so only once the scan has begun.
        self.start(BRJ_SCAN_PROFILE="windows-wia")
        self.assertNotEqual(self.next_document(self.start_job("Feeder"))[0], 200)
        self.assertIn(b"ScannerAdfEmpty", self.s.request("GET", STATUS)[2])
        self.assertIn("the document feeder is empty", self.s.log.read_text())
        self.s.start_fake("--adf", "1", "--rows", "20")
        job = self.start_job("Feeder")
        self.assertEqual(self.next_document(job)[0], 200)
        self.assertEqual(self.next_document(job)[0], 404)

    def test_feeder_drop_mid_next_page_keeps_complete_page(self):
        self.start("--adf", "2", "--rows", "20", "--drop-after-rows", "21")
        job = self.start_job("Feeder")
        status, _, body = self.next_document(job)
        self.assertEqual(status, 200)
        self.assertTrue(body.startswith(PNG))
        # The second page never completed: the job aborts after the queued one.
        self.assertEqual(self.next_document(job)[0], 500)
        self.assertEqual(list(self.s.spool.glob("*/*.png")), [])
        self.assertFalse(list(self.s.spool.rglob("*.part")))
        self.assertIn(b"<pwg:State>Down</pwg:State>", self.s.request("GET", STATUS)[2])
        # The fake still accepts a fresh scan; the failed job released its lock.
        self.s.start_fake("--adf", "1", "--rows", "20")
        job = self.start_job("Feeder")
        self.assertEqual(self.next_document(job)[0], 200)
        self.assertEqual(self.next_document(job)[0], 404)
        self.assertNotIn(b"<pwg:State>Down</pwg:State>", self.s.request("GET", STATUS)[2])

    def test_busy(self):
        self.start("--busy")
        self.assertEqual(self.post()[0], 503)
        self.assertIn(b"<pwg:State>Processing</pwg:State>", self.s.request("GET", STATUS)[2])

    def test_delete_mid_scan(self):
        self.start("--rows", "400", "--row-delay-ms", "20")
        job = self.start_job()
        time.sleep(1)
        self.assertEqual(self.s.request("DELETE", job)[0], 200)
        wait_for(lambda: not any(self.s.spool.iterdir()), 3)
        self.start_job()

    def test_post_client_gone_cancels(self):
        self.start("--greeting-delay-ms", "1500")
        body = settings()
        with socket.create_connection(("127.0.0.1", self.s.port)) as conn:
            conn.sendall(f"POST {JOBS} HTTP/1.1\r\nHost: localhost\r\n"
                         f"Content-Length: {len(body)}\r\n\r\n".encode() + body)
            # Ensure the service is waiting on the scanner before closing.
            wait_for(lambda: "accepted scan connection" in self.s.fake_log.read_text(), 2)
        wait_for(lambda: not any(self.s.spool.iterdir()), 4)
        self.assertNotIn("received X", self.s.fake_log.read_text())
        start = time.monotonic()
        self.start_job()
        self.assertLess(time.monotonic() - start, 8)

    def test_bad_host(self):
        self.start()
        for host in ("evil.example", ""):
            with self.subTest(host=host):
                self.assertEqual(self.s.request("GET", CAPS, headers={"Host": host})[0], 400)

    def test_unknown_path_and_method(self):
        self.start()
        self.assertEqual(self.s.request("GET", "/eSCL/Nope")[0], 404)
        status, headers, _ = self.s.request("PUT", JOBS)
        self.assertEqual(status, 405)
        self.assertEqual(headers["Allow"], "POST")

    def test_second_post_503(self):
        self.start("--rows", "100", "--row-delay-ms", "20")
        self.start_job()
        self.assertEqual(self.post()[0], 503)

    def test_abandoned_job(self):
        self.start("--adf", "3", BRJ_ESCL_UNSERVED_TIMEOUT_MS="1000",
                   BRJ_ESCL_FINISHED_TTL_MS="1000")
        job = self.start_job("Feeder")
        wait_for(lambda: not any(self.s.spool.iterdir()), 5)
        self.assertEqual(self.next_document(job)[0], 404)

    def test_keepalive(self):
        self.start()
        with contextlib.closing(http.client.HTTPConnection("127.0.0.1", self.s.port)) as conn:
            conn.connect()
            sock = conn.sock
            for _ in range(3):
                conn.request("GET", CAPS)
                self.assertEqual(self.s.read(conn)[0], 200)
                self.assertIs(conn.sock, sock)

    def test_connection_limit(self):
        self.start()
        with contextlib.ExitStack() as stack:
            for _ in range(8):
                conn = stack.enter_context(contextlib.closing(
                    http.client.HTTPConnection("127.0.0.1", self.s.port, timeout=5)))
                conn.request("GET", CAPS)
                self.assertEqual(self.s.read(conn)[0], 200)
                self.assertIsNotNone(conn.sock)
            # The listener can reject a connection before it reads a request.
            conn = stack.enter_context(socket.create_connection(("127.0.0.1", self.s.port), 5))
            response = http.client.HTTPResponse(conn)
            response.begin()
            self.assertEqual(response.status, 503)
            self.assertEqual(response.getheader("Connection"), "close")
            response.close()

    def test_expect_continue(self):
        self.start()
        body = settings()
        with socket.create_connection(("127.0.0.1", self.s.port), timeout=10) as conn:
            conn.sendall(f"POST {JOBS} HTTP/1.1\r\nHost: localhost\r\n"
                         f"Content-Length: {len(body)}\r\nExpect: 100-continue\r\n\r\n".encode())
            with conn.makefile("rb") as stream:
                self.assertTrue(stream.readline().startswith(b"HTTP/1.1 100 "))
                while stream.readline() not in (b"\r\n", b""):
                    pass
                conn.sendall(body)
                self.assertTrue(stream.readline().startswith(b"HTTP/1.1 201 "))

    def test_body_limit(self):
        self.start()
        self.assertEqual(self.s.request("POST", JOBS, b"x" * 65537)[0], 413)
        self.assertEqual(self.s.request("POST", JOBS, iter([b"x" * 65536, b"x"]))[0], 413)

    def test_scanimage_airscan(self):
        scanimage = shutil.which("scanimage")
        if not scanimage:
            self.skipTest("scanimage (SANE) is unavailable")
        self.start()
        config = self.s.dir / "sane"
        config.mkdir()
        (config / "dll.conf").write_text("airscan\n")
        (config / "airscan.conf").write_text(
            f'[devices]\n"Test" = http://127.0.0.1:{self.s.port}/eSCL, eSCL\n'
            "[options]\ndiscovery = disable\n")
        env = dict(os.environ, SANE_CONFIG_DIR=str(config))
        listing = subprocess.run([scanimage, "-L"], env=env, capture_output=True,
                                 text=True, timeout=30)
        device = "airscan:e0:Test"
        if device not in listing.stdout:
            self.skipTest("sane-airscan backend unavailable: scanimage -L did not list the configured airscan device")
        output = self.s.dir / "out.png"
        result = subprocess.run(
            [scanimage, "-d", device, "--mode", "Gray", "--resolution", "300",
             "--format=png", "-o", str(output)], env=env, capture_output=True,
            text=True, timeout=60)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue(output.read_bytes().startswith(PNG))

    def test_escl_off(self):
        self.s.start(scanner=False, BRJ_ESCL="off")
        with self.assertRaises(ConnectionRefusedError):
            self.s.request("GET", CAPS)

    def test_unknown_document_during_scan(self):
        self.start("--rows", "300", "--row-delay-ms", "20")
        job = self.start_job()
        path = job + "/NextDocument"
        with socket.create_connection(("127.0.0.1", self.s.port), 5) as conn:
            conn.sendall(f"GET {path} HTTP/1.1\r\nHost: localhost\r\n\r\n".encode())
            wait_for(lambda: path in self.s.log.read_text(), 2)
            unknown = JOBS + "/00000000-0000-0000-0000-000000000000/NextDocument"
            with contextlib.closing(http.client.HTTPConnection(
                    "127.0.0.1", self.s.port, timeout=1)) as request:
                request.request("GET", unknown)
                self.assertEqual(self.s.read(request)[0], 404)

    def test_shutdown_clears_active_scan(self):
        self.start("--adf", "3", "--rows", "100", "--row-delay-ms", "20")
        self.start_job("Feeder")
        wait_for(lambda: any(self.s.spool.glob("*/*.png")), 5)
        stop(self.s.server)
        self.assertEqual(self.s.server.returncode, 0)
        self.assertEqual(list(self.s.spool.iterdir()), [])

    def test_port_taken(self):
        with socket.socket() as v4:
            v4.bind(("127.0.0.1", self.s.port))
            v4.listen()
            self.s.start(scanner=False)
            wait_for(lambda: f"Unable to listen for eSCL on localhost:{self.s.port}"
                     in self.s.log.read_text(), 3)



if __name__ == "__main__":
    unittest.main(verbosity=2)
