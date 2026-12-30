"""Shared helpers for the UI preview tests: start the preview server in-process on a free loopback port."""
import http.client
import os
import sys
import threading

HERE = os.path.dirname(os.path.abspath(__file__))
PREVIEW = os.path.dirname(HERE)
sys.path.insert(0, PREVIEW)

import serve  # noqa: E402
from preview_state import PREVIEW as STATE  # noqa: E402


class Server:
    def __init__(self):
        self.srv = serve.make_server(0)
        self.port = self.srv.server_address[1]
        self.thread = threading.Thread(target=self.srv.serve_forever, daemon=True)
        self.thread.start()

    def request(self, method, path, body=None, headers=None):
        c = http.client.HTTPConnection("127.0.0.1", self.port, timeout=15)
        h = {"Accept-Encoding": "gzip"}
        h.update(headers or {})
        c.request(method, path, body=body, headers=h)
        r = c.getresponse()
        data = r.read()
        hdrs = {k.lower(): v for k, v in r.getheaders()}
        c.close()
        return r.status, hdrs, data

    def close(self):
        serve.LCD.close()   # the LCD program started by the first frame request must not outlive the test
        self.srv.shutdown()
        self.srv.server_close()
