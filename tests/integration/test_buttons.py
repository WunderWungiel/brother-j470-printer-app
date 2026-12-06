"""Exercise scan-button settings and device events through the service."""
import base64
import os
from pathlib import Path
import pwd
import re
import socket
import sys
import tempfile
import unittest
from urllib.parse import urlencode

# Meson runs Python in isolated mode.
sys.path.insert(0, str(Path(__file__).resolve().parent))
from test_escl import Service


class ButtonService(Service):
    def __init__(self, directory):
        super().__init__(directory)
        self.home = self.dir / "home"
        self.home.mkdir()
        self.conf = self.dir / "state" / "buttons.conf"
        with socket.socket(type=socket.SOCK_DGRAM) as event, \
                socket.socket(type=socket.SOCK_DGRAM) as snmp:
            event.bind(("127.0.0.1", 0))
            snmp.bind(("127.0.0.1", 0))
            self.event_port = event.getsockname()[1]
            self.snmp_port = snmp.getsockname()[1]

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


if __name__ == "__main__":
    unittest.main()
