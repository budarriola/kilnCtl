"""The preview can never reach a kiln: static scan of its code, loopback-only bind, a run with outgoing sockets blocked."""
import ast
import gzip
import json
import os
import re
import socket
import unittest

from _harness import PREVIEW, STATE, Server, serve

FORBIDDEN_MODULES = {"socket", "ssl", "urllib.request", "urllib3", "http.client", "ftplib", "smtplib", "telnetlib", "imaplib", "poplib",
                     "nntplib", "xmlrpc", "xmlrpc.client", "asyncio", "requests", "serial", "select", "selectors", "socketserver",
                     "multiprocessing", "ctypes", "importlib", "webbrowser", "pty", "paramiko", "websockets", "aiohttp", "usb", "bluetooth",
                     "mmap", "signal"}
FORBIDDEN_CALLS = {"eval", "exec", "__import__", "compile", "system", "popen", "spawnl", "spawnv", "execv", "execl", "run", "call",
                   "check_call", "check_output", "getoutput", "urlopen", "create_connection", "getaddrinfo", "gethostbyname"}


def product_files():
    out = []
    for fn in sorted(os.listdir(PREVIEW)):
        if fn.endswith(".py"):
            out.append(os.path.join(PREVIEW, fn))
    return out


class StaticScan(unittest.TestCase):
    def test_no_network_serial_or_process_use(self):
        problems = []
        for path in product_files():
            name = os.path.basename(path)
            with open(path, encoding="utf-8") as fh:
                tree = ast.parse(fh.read())
            for node in ast.walk(tree):
                mods = []
                if isinstance(node, ast.Import):
                    mods = [a.name for a in node.names]
                elif isinstance(node, ast.ImportFrom):
                    mods = [node.module or ""] + [(node.module or "") + "." + a.name for a in node.names]
                for m in mods:
                    if m in FORBIDDEN_MODULES or m.split(".")[0] in {"socket", "ssl", "urllib3", "ftplib", "smtplib", "telnetlib", "asyncio", "requests", "serial"}:
                        problems.append("%s imports %s" % (name, m))
                    if m == "subprocess" and name != "lcd_bridge.py":
                        problems.append("%s imports subprocess (only lcd_bridge.py may)" % name)
                    if m in ("urllib.request", "http.client"):
                        problems.append("%s imports %s" % (name, m))
                if isinstance(node, ast.Call):
                    fn = node.func
                    cname = fn.attr if isinstance(fn, ast.Attribute) else getattr(fn, "id", "")
                    if cname in FORBIDDEN_CALLS and not (name == "serial_ok"):
                        problems.append("%s calls %s()" % (name, cname))
                    if cname == "startfile" and name != "serve.py":
                        problems.append("%s calls startfile" % name)
                    if cname == "Popen":
                        # the only process: the local LCD preview program, a fixed list, no shell
                        if name != "lcd_bridge.py":
                            problems.append("%s calls Popen" % name)
                        for kw in node.keywords:
                            if kw.arg == "shell":
                                problems.append("lcd_bridge.py Popen has shell=")
                        if not node.args or not isinstance(node.args[0], ast.List):
                            problems.append("lcd_bridge.py Popen first argument must be a fixed list")
        self.assertEqual(problems, [])

    def test_no_outside_addresses_in_code(self):
        bad = []
        for path in product_files():
            with open(path, encoding="utf-8") as fh:
                src = fh.read()
            for m in re.finditer(r"""(["'])((?:https?|ftp|wss?)://[^"']+)\1""", src):
                url = m.group(2)
                if not re.match(r"https?://(127\.0\.0\.1|localhost|example\.invalid)\b", url) and "%" not in url:
                    bad.append((os.path.basename(path), url))
        self.assertEqual(bad, [])

    def test_bind_address_constant_and_runtime(self):
        self.assertEqual(serve.BIND_HOST, "127.0.0.1")
        s = Server()
        try:
            self.assertEqual(s.srv.server_address[0], "127.0.0.1")
        finally:
            s.close()

    def test_login_never_reads_the_posted_credentials(self):
        with open(os.path.join(PREVIEW, "mock_api.py"), encoding="utf-8") as fh:
            src = fh.read()
        tree = ast.parse(src)
        for node in tree.body:
            if isinstance(node, ast.FunctionDef) and node.name == "login":
                for sub in ast.walk(node):
                    if isinstance(sub, ast.Attribute) and sub.attr in ("body", "headers", "query"):
                        self.fail("login() must not read the request (%s)" % sub.attr)
                return
        self.fail("login() not found")


class Runtime(unittest.TestCase):
    """Load every page and every GET route with outgoing sockets blocked; anything but loopback to the preview port fails."""

    def setUp(self):
        self.attempts = []
        self.server = Server()
        port = self.server.port
        self.orig = {n: getattr(socket.socket, n) for n in ("connect", "connect_ex", "sendto", "sendmsg") if hasattr(socket.socket, n)}
        self.orig_cc, self.orig_ga, self.orig_ghbn = socket.create_connection, socket.getaddrinfo, socket.gethostbyname
        test = self

        def allowed(addr):
            return isinstance(addr, tuple) and len(addr) >= 2 and addr[0] in ("127.0.0.1", "localhost") and addr[1] == port

        def guard(name):
            orig = self.orig[name]

            def f(sock, *a, **k):
                addr = a[-1] if name == "sendto" else (a[0] if a else None)
                if not allowed(addr):
                    test.attempts.append((name, addr))
                    raise OSError("outgoing connection blocked by the isolation test: %s %r" % (name, addr))
                return orig(sock, *a, **k)
            return f
        for n in self.orig:
            setattr(socket.socket, n, guard(n))

        def cc(address, *a, **k):
            if not allowed(address):
                test.attempts.append(("create_connection", address))
                raise OSError("blocked")
            return self.orig_cc(address, *a, **k)

        def ga(host, port_, *a, **k):
            if host not in ("127.0.0.1", "localhost"):
                test.attempts.append(("getaddrinfo", host))
                raise OSError("blocked")
            return self.orig_ga(host, port_, *a, **k)
        socket.create_connection, socket.getaddrinfo = cc, ga

    def tearDown(self):
        for n, f in self.orig.items():
            setattr(socket.socket, n, f)
        socket.create_connection, socket.getaddrinfo = self.orig_cc, self.orig_ga
        self.server.close()

    def test_all_pages_and_routes_with_outgoing_blocked(self):
        try:
            self._load_everything()
        except Exception:
            # a blocked outgoing attempt breaks the request: name that cause as the failure
            self.assertEqual(self.attempts, [], "the preview tried to reach another address")
            raise
        self.assertEqual(self.attempts, [], "the preview tried to reach another address")

    def _load_everything(self):
        s = self.server
        for scen in ("idle_ready", "heating", "update_available", "autotune_result"):
            s.request("POST", "/preview/set", json.dumps({"scenario": scen, "logged_in": True}), {"Content-Type": "application/json"})
            for uri in serve.PAGE_FILES:
                st, h, _ = s.request("GET", uri)
                self.assertEqual(st, 200, uri)
            for (method, path), tier in serve.TIERS.items():
                if method == "GET":
                    st, h, data = s.request("GET", path)
                    self.assertFalse(st == 404 and b"no example answer" in data, path)
        # Action buttons that only play a message must not try to go anywhere either.
        for p in ("/api/update/install", "/api/ota/esp", "/api/sw_reset", "/api/factory_reset"):
            st, _, body = s.request("POST", p, "{}", {"Content-Type": "application/json"})
            self.assertEqual(st, 200, p)


    def test_every_response_has_the_connection_policy(self):
        s = self.server
        for p in ("/preview", "/api/status", "/login", "/app.js", "/api/nope"):
            st, h, _ = s.request("GET", p)
            csp = h.get("content-security-policy", "")
            self.assertIn("connect-src 'self'", csp, p)
            self.assertIn("default-src 'self'", csp, p)

    def test_foreign_host_header_refused(self):
        st, _, _ = self.server.request("GET", "/api/status", headers={"Host": "kiln.example.com"})
        self.assertEqual(st, 403)

    def test_login_accepts_any_input_and_discards_it(self):
        s = self.server
        st, _, body = s.request("POST", "/api/auth/login", json.dumps({"username": "SECRETMARKUSER", "password": "SECRETMARKPW"}),
                                {"Content-Type": "application/json"})
        self.assertEqual(st, 200)
        self.assertNotIn("SECRETMARK", repr(STATE.store) + repr(STATE.scen))
        st, _, body = s.request("GET", "/api/auth/session")
        self.assertEqual(json.loads(body)["role"], "admin")

    def test_kiln_pages_carry_no_preview_mark(self):
        """Owner 2026-12-28: pages look exactly as on the kiln. Only /preview says the data is made up."""
        s = self.server
        s.request("POST", "/preview/set", json.dumps({"logged_in": True}), {"Content-Type": "application/json"})
        for uri, (d, f) in serve.PAGE_FILES.items():
            st, h, body = s.request("GET", uri)
            html = gzip.decompress(body) if h.get("content-encoding") == "gzip" else body
            with open(os.path.join(d, f), "rb") as fh:
                src = fh.read()
            extra = len(html) - len(src)
            self.assertGreater(extra, 0, uri)
            i = src.lower().rfind(b"</body>")  # the page's own end; the script goes in just before it
            injected = html[i:i + extra]
            self.assertEqual(html[:i] + html[i + extra:], src, uri)
            # the only addition is one invisible script: no markup, no words that mark the page
            self.assertRegex(injected, rb"^<script>[^<]*</script>$", uri)
            self.assertNotIn(b"preview", injected.lower(), uri)
        st, h, body = s.request("GET", "/preview")
        self.assertIn(b"made up", body)
        self.assertIn(b"No kiln is connected", body)


if __name__ == "__main__":
    unittest.main()
