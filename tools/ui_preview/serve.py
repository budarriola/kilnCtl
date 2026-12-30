"""Kiln UI preview server. Python 3 standard library only.

Serves the kiln's page files straight from firmware/KilnFW/App/drivers/http (and net), with the same routes, the same
gzip step and the same login redirects as the firmware, and answers the API from example data in memory.

Isolation (see test_isolation.py): listens on 127.0.0.1 only, makes no outgoing connection of any kind, never reads
a request's credentials, and every response carries a Content-Security-Policy that lets page code talk to this
server only.
"""
import gzip
import http.server
import json
import os
import re
import sys
import threading
import urllib.parse

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import lcd_bridge  # noqa: E402
import mock_api  # noqa: E402
import preview_page  # noqa: E402
from preview_state import PREVIEW as P, list_scenarios  # noqa: E402

REPO = os.path.abspath(os.path.join(HERE, "..", ".."))
DRV = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers")
HTTP_DIR = os.path.join(DRV, "http")
NET_DIR = os.path.join(DRV, "net")
BIND_HOST = "127.0.0.1"

CSP = ("default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data: blob:; "
       "connect-src 'self'; frame-src 'self'; frame-ancestors 'self'; form-action 'self'; base-uri 'self'; object-src 'none'")

# page uri -> file, as registered by the firmware's page handlers (wifi_provision_http.c, settings_http.c, zones_http.c, ...)
PAGE_FILES = {
    "/": (HTTP_DIR, "main_page.html"), "/login": (HTTP_DIR, "login_page.html"), "/wifi": (NET_DIR, "wifi_provision_page.html"),
    "/settings": (HTTP_DIR, "settings_page.html"), "/settings/backup": (HTTP_DIR, "backup_page.html"),
    "/settings/display": (HTTP_DIR, "settings_display_page.html"), "/settings/rates": (HTTP_DIR, "rates_page.html"),
    "/settings/zones": (HTTP_DIR, "zones_page.html"), "/settings/kiln_configs": (HTTP_DIR, "kiln_configs_page.html"),
    "/settings/safety": (HTTP_DIR, "safety_config_page.html"), "/settings/security": (NET_DIR, "security_page.html"),
    "/safety": (HTTP_DIR, "safety_page.html"), "/safety/commissioning": (HTTP_DIR, "safety_commissioning_page.html"),
    "/profiles": (HTTP_DIR, "profiles_page.html"), "/live_profile": (HTTP_DIR, "live_profile_page.html"),
    "/diagnostics": (HTTP_DIR, "diagnostics_page.html"), "/readiness": (HTTP_DIR, "readiness_page.html"),
    "/setup": (HTTP_DIR, "setup_wizard_page.html"), "/ota": (NET_DIR, "ota_page.html"),
}
ASSET_FILES = {"/app.js": ("app.js", "text/javascript"), "/nav.js": ("nav.js", "text/javascript"),
               "/theme.css": ("theme.css", "text/css"), "/commissioning_shared.js": ("commissioning_shared.js", "text/javascript")}

# Links that leave the preview are made inert (no marks): clicks on them are cancelled by this invisible script.
INERT_JS = (b"<script>document.addEventListener('click',function(e){var a=e.target&&e.target.closest?e.target.closest('a[href]'):null;"
            b"if(a&&a.origin&&a.origin!==location.origin){e.preventDefault();}},true);</script>")


def load_tiers():
    """Route tiers and the page-shell list, parsed from the firmware's route_tier_table.h."""
    with open(os.path.join(HTTP_DIR, "route_tier_table.h"), encoding="utf-8", errors="replace") as fh:
        src = fh.read()
    tiers = {}
    for m in re.finditer(r'ROUTE_TIER\("([^"]+)",\s*HTTP_(\w+),\s*ROUTE_TIER_(\w+)\)', src):
        tiers[(m.group(2), m.group(1))] = m.group(3)
    shells = set(re.findall(r'PAGE_SHELL_URI\("([^"]+)"\)', src))
    return tiers, shells


TIERS, SHELLS = load_tiers()


class Req:
    def __init__(self, method, path, query, body, headers):
        self.method, self.path, self.query, self.body, self.headers = method, path, query, body, headers


def parse_body(raw, ctype):
    if not raw:
        return {}
    text = raw.decode("utf-8", "replace")
    if "json" in (ctype or "") or text.lstrip().startswith(("{", "[")):
        try:
            d = json.loads(text)
            return d if isinstance(d, dict) else {"_": d}
        except ValueError:
            pass
    return {k: v[0] for k, v in urllib.parse.parse_qs(text, keep_blank_values=True).items()}


LCD = lcd_bridge.LcdBridge()


def lcd_sync():
    if LCD.available:
        LCD.command("scenario " + os.path.join(HERE, "scenarios", P.scen["name"] + ".json"))
        LCD.command("unit " + P.unit)
        LCD.command("speed %g" % P.speed)


class Handler(http.server.BaseHTTPRequestHandler):
    server_version = "KilnPreview/1"
    protocol_version = "HTTP/1.1"

    def log_message(self, fmt, *args):
        pass

    # ---- plumbing ----------------------------------------------------------
    def send(self, status, ctype, body, extra=None, shell=False):
        if isinstance(body, str):
            body = body.encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("Content-Security-Policy", CSP)
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Cache-Control", "no-store" if shell else "no-cache")
        for k, v in (extra or {}).items():
            self.send_header(k, v)
        self.end_headers()
        if self.command != "HEAD":
            self.wfile.write(body)

    def send_json(self, obj, status=200):
        self.send(status, "application/json", json.dumps(obj))

    def host_ok(self):
        host = (self.headers.get("Host") or "").rsplit(":", 1)[0].strip("[]").lower()
        return host in ("127.0.0.1", "localhost", "")

    def accepts_gzip(self):
        ae = self.headers.get("Accept-Encoding")
        if ae is None:
            return True
        for part in ae.split(","):
            name, _, q = part.strip().partition(";")
            name = name.strip().lower()
            if name in ("gzip", "x-gzip", "*"):
                return "q=0" not in q.replace(" ", "").replace("q=0.", "q=x")
        return False

    def send_file_gz(self, path, ctype, shell=False):
        """The firmware stores pages gzipped at build time and refuses a client that excludes gzip; same here."""
        with open(path, "rb") as f:
            data = f.read()
        if ctype.startswith("text/html"):
            i = data.lower().rfind(b"</body>")
            data = data[:i] + INERT_JS + data[i:] if i >= 0 else data + INERT_JS
        if not self.accepts_gzip():
            return self.send(406, "text/plain", "This page is only stored compressed. Retry allowing gzip in Accept-Encoding.")
        self.send(200, ctype + "; charset=utf-8" if ctype.startswith("text/") else ctype, gzip.compress(data, 6), {"Content-Encoding": "gzip"}, shell)

    def not_found(self, what):
        sys.stderr.write("PREVIEW 404: no example answer for %s %s\n" % (self.command, what))
        sys.stderr.flush()
        self.send(404, "text/plain", "Nothing matches the given URI (preview: no example answer for this route)")

    # ---- dispatch ----------------------------------------------------------
    def do_HEAD(self):
        self.do_GET()

    def do_GET(self):
        self.dispatch("GET")

    def do_POST(self):
        self.dispatch("POST")

    def dispatch(self, method):
        if not self.host_ok():
            return self.send(403, "text/plain", "Only this computer may use the preview.")
        u = urllib.parse.urlsplit(self.path)
        path = u.path.rstrip("/") if len(u.path) > 1 else u.path
        query = urllib.parse.parse_qs(u.query, keep_blank_values=True)
        raw = b""
        n = int(self.headers.get("Content-Length") or 0)
        if n:
            raw = self.rfile.read(min(n, 4 * 1024 * 1024))
        body = parse_body(raw, self.headers.get("Content-Type")) if method == "POST" else {}
        if path.startswith("/preview"):
            return self.preview(method, path, body)
        with P.lock:
            return self.kiln(method, path, query, body)

    def kiln(self, method, path, query, body):
        tier = TIERS.get((method, path))
        if tier is None:
            return self.not_found(path)
        # login gate, as http_auth_http.c: no session -> page shells get a 302 to /?next=, API routes a 401
        if tier not in (None, "OPEN") and not P.logged_in:
            if method == "GET" and path in SHELLS:
                return self.send(302, "text/plain", "", {"Location": "/?next=" + path})
            return self.send(401, "text/plain", "authentication required")
        if method == "GET" and path in ASSET_FILES:
            f, ct = ASSET_FILES[path]
            return self.send_file_gz(os.path.join(HTTP_DIR, f), ct)
        if method == "GET" and path in PAGE_FILES:
            d, f = PAGE_FILES[path]
            return self.send_file_gz(os.path.join(d, f), "text/html", shell=P.logged_in and path in SHELLS)
        h = mock_api.ROUTES.get((method, path))
        if h is None:
            return self.not_found(path)
        try:
            res = h(Req(method, path, query, body, self.headers))
        except Exception as e:  # a mistake in the example data must show, never hang the page
            sys.stderr.write("PREVIEW 500: %s %s: %r\n" % (method, path, e))
            return self.send(500, "application/json", json.dumps({"ok": False, "error": "preview example data error: %r" % (e,)}))
        if isinstance(res, tuple):
            status, ctype, data = res
            extra = {}
            if ctype in ("text/csv", "application/octet-stream") or "export" in path or "bundle" in path:
                extra["Content-Disposition"] = 'attachment; filename="preview_example' + (".csv" if ctype == "text/csv" else ".json") + '"'
            return self.send(status, ctype, data, extra)
        return self.send_json(res)

    # ---- /preview ------------------------------------------------------------
    def preview(self, method, path, body):
        if method == "GET" and path == "/preview":
            html = preview_page.HTML.replace("__PAGES__", json.dumps(preview_page.PAGES))
            return self.send(200, "text/html; charset=utf-8", html)
        if method == "GET" and path == "/preview/state":
            with P.lock:
                return self.send_json({"scenarios": [{"name": s["name"], "title": s["title"]} for s in list_scenarios()],
                                       "scenario": P.scen["name"], "unit": P.unit, "logged_in": P.logged_in, "speed": P.speed,
                                       "lcd": LCD.available, "lcd_reason": LCD.reason()})
        if method == "POST" and path == "/preview/set":
            with P.lock:
                if "scenario" in body:
                    try:
                        P.load(str(body["scenario"]))
                    except OSError:
                        return self.send_json({"ok": False, "error": "unknown scenario"}, 404)
                if "unit" in body and body["unit"] in ("C", "F"):
                    P.unit = body["unit"]
                if "logged_in" in body:
                    P.logged_in = bool(body["logged_in"])
                if "speed" in body:
                    P.set_speed(float(body["speed"]))
            lcd_sync()
            return self.send_json({"ok": True})
        if method == "GET" and path == "/preview/lcd/frame":
            png = LCD.frame_png() if LCD.available else None
            if png is None:
                return self.send(503, "text/plain", "LCD preview not built yet")
            return self.send(200, "image/png", png)
        if method == "POST" and path == "/preview/lcd/input":
            if not LCD.available:
                return self.send_json({"ok": False, "error": "LCD preview not built yet"}, 503)
            if body.get("type") == "press":
                LCD.command("press %d %d" % (int(body.get("x", 0)), int(body.get("y", 0))))
            elif body.get("type") == "release":
                LCD.command("release")
            return self.send_json({"ok": True})
        return self.not_found(path)


def make_server(port=0):
    srv = http.server.ThreadingHTTPServer((BIND_HOST, port), Handler)
    srv.daemon_threads = True
    return srv


def main(argv):
    port = 0
    open_browser = "--no-browser" not in argv
    for a in argv:
        if a.startswith("--port="):
            port = int(a.split("=", 1)[1])
    srv = make_server(port)
    url = "http://127.0.0.1:%d/preview" % srv.server_address[1]
    print("Kiln UI preview is running at " + url)
    print("Example data only. Nothing here is connected to a kiln. Close this window to stop it.")
    sys.stdout.flush()
    lcd_sync()
    if open_browser and hasattr(os, "startfile"):
        threading.Timer(0.5, lambda: os.startfile(url)).start()
    try:
        srv.serve_forever()
    except KeyboardInterrupt:
        pass
    finally:
        LCD.close()


if __name__ == "__main__":
    main(sys.argv[1:])
