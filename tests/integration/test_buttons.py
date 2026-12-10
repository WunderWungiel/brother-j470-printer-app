# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise scan-button settings and device events through the service."""
import base64
import json
import os
from pathlib import Path
import pwd
import re
import socket
import subprocess
import sys
import tempfile
import time
import unittest
from urllib.parse import urlencode

# Meson runs Python in isolated mode.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_escl import CAPS, JOBS, STATUS, Service, settings, stop, wait_for


APP_NUMBERS = {"IMAGE": 1, "OCR": 3, "EMAIL": 2, "FILE": 5}


def default_lcd_name():
    return "".join(c for c in socket.gethostname() if " " <= c <= "~" and c not in '";=')[:15] or "Linux"


class ButtonService(Service):
    def __init__(self, directory):
        super().__init__(directory)
        self.home = self.dir / "home"
        self.home.mkdir()
        self.conf = self.dir / "state" / "buttons.conf"
        self.scans = self.home / "Pictures" / "Scans"
        self.reg_log = self.dir / "registration.jsonl"
        self.skey = None
        with socket.socket(type=socket.SOCK_DGRAM) as event, \
                socket.socket(type=socket.SOCK_DGRAM) as snmp:
            event.bind(("127.0.0.1", 0))
            snmp.bind(("127.0.0.1", 0))
            self.event_port = event.getsockname()[1]
            self.snmp_port = snmp.getsockname()[1]

    def start_skey(self, *, silent=False):
        stop(self.skey)
        args = [sys.executable, "-IB", os.environ["BRJ_SKEY_FAKE"],
                "--snmp-port", str(self.snmp_port), "--log", str(self.reg_log)]
        if silent:
            args.append("--silent")
        startup_log = self.dir / "skey.log"
        with startup_log.open("wb") as log:
            self.skey = subprocess.Popen(args, stdout=log, stderr=subprocess.STDOUT)

        def listening():
            log = startup_log.read_text()
            if self.skey.poll() is not None:
                raise AssertionError(f"SNMP fake exited {self.skey.returncode}: {log}")
            return "listening " in log

        wait_for(listening, 5)

    def registrations(self):
        return [json.loads(line) for line in self.reg_log.read_text().splitlines()]

    def press(self, func, *, seq=1, user=None):
        user = user or default_lcd_name()
        event = (f'TYPE=BR;BUTTON=SCAN;USER="{user}";FUNC={func};'
                 f'HOST=127.0.0.1:{self.event_port};APPNUM={APP_NUMBERS[func]};'
                 f'P1=0;P2=0;P3=0;P4=0;REGID=1;SEQ={seq};').encode("ascii")
        packet = bytes((2, 0, len(event) + 5, 0x30)) + event
        with socket.socket(type=socket.SOCK_DGRAM) as sender:
            address = ("127.0.0.1", self.event_port)
            sender.sendto(packet, address)
            time.sleep(0.2)
            sender.sendto(packet, address)

    def close(self):
        super().close()
        stop(self.skey)

    def start(self, auth="off", **overrides):
        env = dict(HOME=str(self.home), BRJ_AUTH_SERVICE=auth, BRJ_BUTTONS="on",
                   BRJ_BUTTON_PORT=str(self.event_port),
                   BRJ_DEVICE_SNMP_PORT=str(self.snmp_port))
        env.update(overrides)
        super().start(**env)

    def page(self):
        return self.request("GET", "/buttons", port=self.ipp_port)

    def post(self, fields, *, authorization=None, with_token=True):
        headers = {"Content-Type": "application/x-www-form-urlencoded"}
        if authorization:
            headers["Authorization"] = authorization
        if with_token:
            status, _, page = self.page()
            assert status == 200, (status, page)
            token = re.search(rb'name="(session(?:-key)?)" value="([^"]+)"', page)
            assert token, page
            fields = {token[1].decode(): token[2].decode(), **fields}
        return self.request("POST", "/buttons", urlencode(fields).encode(), headers,
                            port=self.ipp_port)


class ButtonsServiceTest(unittest.TestCase):
    def setUp(self):
        directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.s = ButtonService(directory)
        self.addCleanup(self.s.close)

    def test_buttons_page_lists_settings(self):
        self.s.start()
        status, _, body = self.s.page()
        self.assertEqual(status, 200, body)
        self.assertIn(b'name="lcd_name"', body)
        self.assertEqual(len(re.findall(rb'name="[a-z]+_command"', body)), 4)
        self.assertIn(str(self.s.home / "Pictures" / "Scans").encode(), body)

    def test_buttons_post_saves(self):
        self.s.start()
        status, _, body = self.s.post({"lcd_name": "tester", "ocr_command": "true"})
        self.assertEqual(status, 200, body)
        self.assertIn(b"Saved.", body)
        self.assertIn(b'value="tester"', body)
        self.assertIn(b'value="true"', body)
        text = self.s.conf.read_text()
        self.assertIn("lcd_name=tester\n", text)
        self.assertIn("ocr_command=true\n", text)
        self.assertIn("enabled=no\n", text)
        self.assertEqual(self.s.conf.stat().st_mode & 0o777, 0o600)

    def test_buttons_post_needs_auth(self):
        self.s.start(auth="")
        status, headers, body = self.s.post({"enabled": "yes", "lcd_name": "unauthorized"})
        self.assertEqual(status, 401, body)
        self.assertTrue(headers["WWW-Authenticate"].startswith("Basic "))
        self.assertFalse(self.s.conf.exists())

    def test_buttons_post_forbids_other_user(self):
        self.s.start(auth="")
        owner = pwd.getpwuid(os.geteuid()).pw_name
        other = owner + "-other"
        credentials = base64.b64encode(f"{other}:password".encode()).decode()
        status, _, body = self.s.post({"lcd_name": "unauthorized"},
                                      authorization=f"Basic {credentials}")
        self.assertEqual(status, 403, body)
        self.assertIn(f"Only {owner} can change scan-button settings.".encode(), body)
        self.assertFalse(self.s.conf.exists())

    def test_buttons_post_requires_csrf_even_when_auth_off(self):
        self.s.start()
        status, _, body = self.s.post({"lcd_name": "unauthorized"}, with_token=False)
        self.assertEqual(status, 400, body)
        self.assertIn(b"Invalid form submission.", body)
        self.assertFalse(self.s.conf.exists())

    def test_bad_setting_shows_error(self):
        self.s.start()
        self.assertIn(b"Saved.", self.s.post({"enabled": "yes", "lcd_name": "before"})[2])
        original = self.s.conf.read_bytes()
        status, _, body = self.s.post({"enabled": "yes", "file_mode": "lineart",
                                       "file_format": "jpeg"})
        self.assertEqual(status, 200, body)
        self.assertIn(b"file", body)
        self.assertIn(b"file: lineart requires PNG", body)
        self.assertNotIn(b"Saved.", body)
        self.assertEqual(self.s.conf.read_bytes(), original)


class FakeDeviceTest(unittest.TestCase):
    def setUp(self):
        directory = Path(self.enterContext(tempfile.TemporaryDirectory()))
        self.s = ButtonService(directory)
        self.addCleanup(self.s.close)

    def start(self, *scan_args, silent=False, registered=True, **env):
        # The synthetic scanner sends raw grayscale rows. Keep the normal
        # JPEG format while selecting a mode the fake can produce.
        self.s.conf.parent.mkdir()
        self.s.conf.write_text("image_mode=gray\nemail_mode=gray\nfile_mode=gray\n")
        self.s.start_fake(*scan_args)
        self.s.start_skey(silent=silent)
        self.s.start(**env)
        if registered:
            wait_for(lambda: "Registered as " in self.s.log.read_text(), 3)

    def saved(self, func, count=1):
        files = wait_for(lambda: self.pages(func, count), 15)
        wait_for(lambda: f"Button {func}: {count} page(s) saved" in self.s.log.read_text(), 5)
        return files

    def pages(self, func, count):
        files = sorted(self.s.scans.glob(f"{func}-*.jpg"))
        return files if len(files) == count else None

    def test_registers_with_fake(self):
        self.start()
        request = wait_for(self.s.registrations, 3)[0]
        self.assertEqual(request, {"user": default_lcd_name(),
                                   "host": f"127.0.0.1:{self.s.event_port}",
                                   "funcs": ["IMAGE", "OCR", "EMAIL", "FILE"]})

    def test_press_scans_to_folder(self):
        self.start()
        self.s.press("FILE")
        page, = self.saved("file")
        self.assertTrue(page.name.endswith("-1.jpg"))
        self.assertTrue(page.read_bytes().startswith(b"\xff\xd8"))
        self.assertEqual(self.s.log.read_text().count("Button file pressed"), 1)

    def test_adf_press_saves_all_pages(self):
        self.start("--adf", "3")
        self.s.press("IMAGE")
        files = self.saved("image", 3)
        self.assertEqual([p.name.rsplit("-", 1)[1] for p in files],
                         ["1.jpg", "2.jpg", "3.jpg"])
        self.assertEqual(len({p.name.rsplit("-", 1)[0] for p in files}), 1)

    def test_command_runs(self):
        self.start()
        status, _, page = self.s.post({
            "enabled": "yes", "email_command": 'printf "%s\\n" "$@" > files.tmp && mv files.tmp files.txt',
        })
        self.assertEqual(status, 200, page)
        self.assertIn(b"Saved.", page)
        self.s.press("EMAIL")
        expected, = self.saved("email")
        marker = self.s.scans / "files.txt"
        wait_for(marker.is_file, 5)
        self.assertEqual(marker.read_text().splitlines(), [str(expected)])

    def scanner_state(self, value):
        status, _, body = self.s.request("GET", STATUS)
        self.assertEqual(status, 200, body)
        return f"<pwg:State>{value}</pwg:State>".encode() in body

    def test_escl_reports_processing_during_button_scan(self):
        self.start("--rows", "80", "--row-delay-ms", "50")
        self.s.press("FILE")
        wait_for(lambda: self.scanner_state("Processing"), 3)
        self.saved("file")
        wait_for(lambda: self.scanner_state("Idle"), 5)

    def test_escl_post_during_button_scan_is_busy(self):
        self.start("--rows", "80", "--row-delay-ms", "50")
        self.s.press("FILE")
        wait_for(lambda: self.scanner_state("Processing"), 3)
        status, _, body = self.s.request("POST", JOBS, settings(),
                                         {"Content-Type": "text/xml"})
        self.assertEqual(status, 503, body)
        self.saved("file")

    def test_no_reply_shown_on_page(self):
        self.start(silent=True, registered=False)
        # Production waits 3 seconds per attempt for up to 3 attempts.
        wait_for(lambda: b"No reply" in self.s.page()[2], 12)

    def test_registrar_recovers_after_no_reply(self):
        self.start(silent=True, registered=False, BRJ_BUTTON_REGISTER_S="1")
        wait_for(lambda: b"No reply" in self.s.page()[2], 12)
        # The device starts answering; the next retry registers without a
        # service restart and a press then saves one clean scan.
        self.s.start_skey()
        wait_for(lambda: b"Registered" in self.s.page()[2], 15)
        self.s.press("FILE")
        page, = self.saved("file")
        self.assertTrue(page.read_bytes().startswith(b"\xff\xd8"))

    def test_adf_drop_mid_next_page_saves_complete_page_only(self):
        self.start("--adf", "2", "--rows", "20", "--drop-after-rows", "21")
        status, _, page = self.s.post({
            "enabled": "yes",
            "email_command": 'printf "%s\\n" "$@" > files.tmp && mv files.tmp files.txt',
        })
        self.assertEqual(status, 200, page)
        self.s.press("EMAIL")
        saved, = wait_for(lambda: self.pages("email", 1), 15)
        wait_for(lambda: "Button email: " in self.s.log.read_text()
                 and "(1 page(s) saved)" in self.s.log.read_text(), 5)
        # The post-scan command belongs to the whole batch and must not run.
        self.assertFalse((self.s.scans / "files.txt").exists())
        staging = self.s.scans / ".brother-j470-staging"
        self.assertEqual(list(staging.iterdir()), [])
        # The failed press released the device lock; a fresh press still works.
        self.s.start_fake("--adf", "1", "--rows", "20")
        self.s.press("FILE")
        again, = self.saved("file")
        self.assertTrue(again.read_bytes().startswith(b"\xff\xd8"))

    def test_port_in_use(self):
        with socket.socket(type=socket.SOCK_DGRAM) as occupied:
            occupied.bind(("0.0.0.0", self.s.event_port))
            self.start(registered=False)
            self.assertEqual(self.s.request("GET", CAPS)[0], 200)
            status, _, body = self.s.page()
            self.assertEqual(status, 200, body)
            self.assertIn(f"port {self.s.event_port} is in use".encode(), body)
            self.assertEqual(self.s.registrations(), [])

    def test_buttons_off(self):
        self.start(registered=False, BRJ_BUTTONS="off")
        self.assertEqual(self.s.page()[0], 404)
        time.sleep(2)
        self.assertEqual(self.s.registrations(), [])


if __name__ == "__main__":
    unittest.main(verbosity=2)
