"""Tests for kilnctrl.kiln_run_logger against a local fake HTTP server (no hardware).

Canned bodies: exec and status come from the first line of the real capture
excerpt tests/fixtures/p7_fuzzy0_http_excerpt.jsonl. The autotune body uses the
key names from dashboard_json.c / dashboard_autotune_http.c (az_status_append).
"""
from __future__ import annotations

import copy
import csv
import json
import os
import socket
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import pytest

from kilnctrl import http_auth
from kilnctrl import http_capture_log as hc
from kilnctrl import kiln_run_logger as krl

FIXTURE = os.path.join(os.path.dirname(__file__), "fixtures", "p7_fuzzy0_http_excerpt.jsonl")
with open(FIXTURE, "r", encoding="utf-8") as _fh:
    _LINE = json.loads(_fh.readline())
EXEC = _LINE["exec"]
STATUS = _LINE["status"]
CONTROL = {"state": "running", "zone_mask": 7, "target_c": 43.95, "ramp_lock_held": False,
           "ramp_lock_lagging_mask": 0, "zones": EXEC["zones"]}
AUTOTUNE = {"state": "running", "sub_phase": "climb", "method": "allzones", "zone": 1, "elapsed_s": 900,
            "actual_c": 120.5, "actual_valid": True, "duty": 0.8, "scope": "all", "az_phase": 1,
            "az_phase_name": "bringup", "az_flags": 3, "az_flag_names": ["flag_a", "flag_b"],
            "est_remaining_s": 7200, "t_test_c": 700.0, "t_test_stated_c": 800.0, "t_test_defaulted": False,
            "az_tuned_zones": [0, 1, 2]}
ZONES_CFG = {"zones": [{"zone": 0, "kp": 1.0, "password": "hunter2", "wifi_pass": "hunter2"}],
             "boot_button_bypass_active": False}


class Fake:
    """Mutable fake kiln. Bodies keyed by path; modes keyed by path."""

    def __init__(self):
        self.bodies = {
            "/api/status": STATUS, "/api/profile_exec": EXEC, "/api/control": CONTROL, "/api/autotune": AUTOTUNE,
            "/api/thermo/faults": {"ok": True}, "/api/board_temps": {"ok": True}, "/api/zones_diag": {"ok": True},
            "/api/zones": ZONES_CFG,
        }
        self.mode = {}            # path -> "500" | "slow" | "bad"
        self.requests = []        # (method, path)
        self.require_auth = False
        self.valid_cookie = None
        self.logins = 0

    def handler(self):
        fake = self

        class H(BaseHTTPRequestHandler):
            def log_message(self, *a):
                pass

            def _do(self, method):
                path = self.path.split("?")[0]
                fake.requests.append((method, path))
                if method == "POST" and path == http_auth.LOGIN_PATH:
                    n = int(self.headers.get("Content-Length") or 0)
                    self.rfile.read(n)
                    fake.logins += 1
                    fake.valid_cookie = f"sid{fake.logins}"
                    self.send_response(200)
                    self.send_header("Set-Cookie", f"{http_auth.SESSION_COOKIE_NAME}={fake.valid_cookie}; Path=/")
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                if fake.require_auth:
                    ck = self.headers.get("Cookie") or ""
                    if not fake.valid_cookie or f"{http_auth.SESSION_COOKIE_NAME}={fake.valid_cookie}" not in ck:
                        self.send_response(401)
                        self.send_header("Content-Length", "0")
                        self.end_headers()
                        return
                mode = fake.mode.get(path)
                if mode == "500":
                    self.send_response(500)
                    self.send_header("Content-Length", "4")
                    self.end_headers()
                    self.wfile.write(b"boom")
                    return
                if mode == "slow":
                    time.sleep(1.2)
                body = fake.bodies.get(path)
                if body is None:
                    self.send_response(404)
                    self.send_header("Content-Length", "0")
                    self.end_headers()
                    return
                data = b"{not json" if mode == "bad" else json.dumps(body).encode()
                self.send_response(200)
                self.send_header("Content-Type", "application/json")
                self.send_header("Content-Length", str(len(data)))
                self.end_headers()
                try:
                    self.wfile.write(data)
                except OSError:
                    pass

            def do_GET(self):
                self._do("GET")

            def do_POST(self):
                self._do("POST")

        return H


@pytest.fixture()
def fake():
    f = Fake()
    srv = ThreadingHTTPServer(("127.0.0.1", 0), f.handler())
    srv.daemon_threads = True
    th = threading.Thread(target=srv.serve_forever, daemon=True)
    th.start()
    f.host = f"127.0.0.1:{srv.server_address[1]}"
    yield f
    srv.shutdown()
    srv.server_close()


@pytest.fixture(autouse=True)
def _creds(monkeypatch):
    monkeypatch.setenv(http_auth.USERNAME_ENV, "tester")
    monkeypatch.setenv(http_auth.PASSWORD_ENV, "not-a-real-password")
    http_auth.clear_sessions()


def make_logger(fake, tmp_path, **kw):
    client = krl.KilnReadClient(fake.host, timeout=kw.pop("timeout", 0.5))
    return krl.RunLogger(client, str(tmp_path / "run"), period_s=0.01, sleep=lambda s: None, **kw)


def lines(path):
    with open(path, "r", encoding="utf-8") as fh:
        return [json.loads(x) for x in fh if x.strip()]


def test_normal_cycle_writes_everything(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    lg.run(once=True)
    d = tmp_path / "run"
    for name in ("poll.jsonl", "readings.csv", "events.log", "snapshot_start.json", "snapshot_end.json"):
        assert (d / name).exists(), name
    rec = lines(d / "poll.jsonl")[0]
    assert rec["exec"] == EXEC and rec["status"] == STATUS and rec["control"] == CONTROL
    assert rec["autotune"] == AUTOTUNE and "safety" in rec and "t" in rec
    rows = list(csv.DictReader(open(d / "readings.csv", encoding="utf-8")))
    assert len(rows) == 1 and list(rows[0].keys()) == krl.CSV_HEADER
    r = rows[0]
    assert r["z0_temp_c"] == "43.77" and r["z1_duty"] == "0.325" and r["at_phase"] == "bringup"
    assert r["at_flag_names"] == "flag_a|flag_b" and r["t_test_taken_c"] == "700.0" and r["t_test_stated_c"] == "800.0"
    assert r["safety_tc_c"] == "40.77" and r["uptime_s"] == "16487" and r["heap_free"] == "37947"
    assert r["z0_amps"] == "0.0"  # a measured zero stays zero
    snap = json.load(open(d / "snapshot_start.json", encoding="utf-8"))
    assert "zones" in snap["bodies"] and "watchdog_cfg" in snap["errors"]  # 404 on the fake is recorded, not fatal
    assert {m for m, _ in fake.requests} == {"GET"}


def test_missing_values_are_empty_not_zero(fake, tmp_path):
    fake.bodies["/api/autotune"] = {"state": "idle"}
    fake.bodies["/api/status"] = {k: v for k, v in STATUS.items() if k not in ("ct_current_a", "safety_temp_c")}
    lg = make_logger(fake, tmp_path)
    lg.run(once=True)
    r = list(csv.DictReader(open(tmp_path / "run" / "readings.csv", encoding="utf-8")))[0]
    assert r["z0_amps"] == "" and r["safety_tc_c"] == "" and r["t_test_taken_c"] == "" and r["est_remaining_s"] == ""


@pytest.mark.parametrize("method", ["POST", "PUT", "DELETE", "PATCH", "HEAD", "post"])
def test_wrapper_refuses_other_methods(fake, method):
    c = krl.KilnReadClient(fake.host, timeout=0.5)
    with pytest.raises(krl.RefusedRequest):
        c.request(method, "/api/status")
    assert fake.requests == []


@pytest.mark.parametrize("path", ["/api/profile_exec/start", "/api/safety/clear_trip", "/api/status?x=1",
                                  "/api/autotune/start", "/api/update/fetch", "/", "api/status"])
def test_wrapper_refuses_unknown_paths(fake, path):
    c = krl.KilnReadClient(fake.host, timeout=0.5)
    with pytest.raises(krl.RefusedRequest):
        c.request("GET", path)
    assert fake.requests == []


def test_allowlist_has_no_state_changing_names():
    bad = ("start", "stop", "abort", "accept", "clear", "reboot", "logout", "update", "save", "apply", "delete")
    for p in krl.ALLOWED_PATHS:
        assert not any(b in p for b in bad), p


def test_http_500_survived(fake, tmp_path):
    fake.mode["/api/control"] = "500"
    lg = make_logger(fake, tmp_path)
    assert lg.poll_once() is False
    ev = open(tmp_path / "run" / "events.log", encoding="utf-8").read()
    assert "poll error: /api/control: HTTP 500" in ev
    fake.mode.clear()
    assert lg.poll_once() is True


def test_timeout_survived(fake, tmp_path):
    fake.mode["/api/status"] = "slow"
    lg = make_logger(fake, tmp_path, timeout=0.2)
    assert lg.poll_once() is False
    recs = lines(tmp_path / "run" / "poll.jsonl")
    assert recs[-1]["kind"] == "error" and "/api/status" in recs[-1]["errors"]


def test_connection_refused_survived(tmp_path):
    s = socket.socket()
    s.bind(("127.0.0.1", 0))
    port = s.getsockname()[1]
    s.close()
    client = krl.KilnReadClient(f"127.0.0.1:{port}", timeout=0.3)
    lg = krl.RunLogger(client, str(tmp_path / "run"), period_s=0.01, sleep=lambda s_: None)
    assert lg.poll_once() is False and lg.error_count == 1
    assert "poll error" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def test_malformed_body_survived(fake, tmp_path):
    fake.mode["/api/profile_exec"] = "bad"
    lg = make_logger(fake, tmp_path)
    assert lg.poll_once() is False
    assert "malformed JSON" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def test_unexpected_exception_in_poll_is_guarded(fake, tmp_path, monkeypatch):
    lg = make_logger(fake, tmp_path)

    def boom(*a, **k):
        raise RuntimeError("unexpected")

    monkeypatch.setattr(lg, "_fetch_json", boom)
    assert lg.poll_once() is False
    assert lg.error_count == 1
    assert lg.poll_once() is False  # still alive


def test_backoff_steps_and_reset(fake, tmp_path):
    lg = krl.RunLogger(krl.KilnReadClient(fake.host), str(tmp_path / "run"), period_s=5.0)
    got = []
    for streak in (0, 1, 2, 3, 4, 9):
        lg.fail_streak = streak
        got.append(lg.next_delay())
    assert got == [5.0, 10.0, 20.0, 40.0, 60.0, 60.0]


def test_run_loop_keeps_going_through_errors(fake, tmp_path):
    fake.mode["/api/status"] = "500"
    lg = make_logger(fake, tmp_path, backoff_steps=(0.001, 0.002))
    n = {"c": 0}

    def stop():
        n["c"] += 1
        return n["c"] > 3

    lg.run(stop=stop)
    assert lg.cycle >= 3 and lg.error_count >= 3


def test_relogin_at_most_once_per_minute(fake, tmp_path):
    fake.require_auth = True
    now = {"t": 1000.0}
    c = krl.KilnReadClient(fake.host, timeout=0.5, clock=lambda: now["t"])
    assert c.get("/api/status")[0] == 200 and fake.logins == 1
    fake.valid_cookie = "expired"
    with pytest.raises(krl.PollError):
        c.get("/api/status")           # 401 again within a minute: no second login
    assert fake.logins == 1
    now["t"] += 61
    assert c.get("/api/status")[0] == 200 and fake.logins == 2
    posts = [p for m, p in fake.requests if m == "POST"]
    assert posts == [http_auth.LOGIN_PATH] * 2


def test_relogin_event_logged(fake, tmp_path):
    fake.require_auth = True
    lg = make_logger(fake, tmp_path)
    assert lg.poll_once() is True
    assert "session re-login" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def test_uptime_backwards_is_reboot_event(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    assert lg.poll_once()
    st = copy.deepcopy(STATUS)
    st["uptime_s"] = 12
    st["reset_reason"] = "panic"
    fake.bodies["/api/status"] = st
    assert lg.poll_once()
    ev = open(tmp_path / "run" / "events.log", encoding="utf-8").read()
    assert "REBOOT" in ev and "panic" in ev


def test_change_events(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    lg.poll_once()
    at = copy.deepcopy(AUTOTUNE)
    at["az_phase_name"] = "relay"
    at["az_flag_names"] = ["flag_b", "flag_c"]
    fake.bodies["/api/autotune"] = at
    ex = copy.deepcopy(EXEC)
    ex["state"] = "idle"
    fake.bodies["/api/profile_exec"] = ex
    st = copy.deepcopy(STATUS)
    st["diag_trip_mask"] = 32
    fake.bodies["/api/status"] = st
    lg.poll_once()
    ev = open(tmp_path / "run" / "events.log", encoding="utf-8").read()
    for want in ("autotune phase: bringup to relay", "autotune flag set: flag_c",
                 "autotune flag cleared: flag_a", "run state: running to idle", "trip mask"):
        assert want in ev, want


def test_gap_event(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    tick = {"t": 1_000_000.0}
    lg._wall = lambda: tick["t"]
    lg.poll_once()
    tick["t"] += 120
    lg.poll_once()
    assert "polling gap of 120 s" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def test_end_snapshot_when_run_returns_to_idle(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    n = {"c": 0}

    def stop():
        n["c"] += 1
        if n["c"] == 1:
            ex = copy.deepcopy(EXEC)
            ex["state"] = "idle"
            fake.bodies["/api/profile_exec"] = ex
            at = copy.deepcopy(AUTOTUNE)
            at["state"] = "done"
            fake.bodies["/api/autotune"] = at
        return n["c"] >= 3

    lg.run(stop=stop)
    d = tmp_path / "run"
    assert (d / "snapshot_end.json").exists()
    assert not (d / "snapshot_end_2.json").exists()  # written once, not again at shutdown
    assert "run returned to idle" in open(d / "events.log", encoding="utf-8").read()


def test_secrets_stripped_from_snapshot(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    lg.run(once=True)
    text = open(tmp_path / "run" / "snapshot_start.json", encoding="utf-8").read()
    assert "hunter2" not in text
    assert "<stripped>" in text
    assert "boot_button_bypass_active" in text  # "bypass" is not a secret key


def test_strip_secrets_unit():
    src = {"a": {"password": "x", "wifi_password": "y", "psk": "z", "totp_secret": "q", "session_token": "t",
                 "kiln_sid": "s", "ok": 1}, "l": [{"api_key": "k", "zone": 2}], "bypass": True}
    out = krl.strip_secrets(src)
    assert out["a"] == {"password": "<stripped>", "wifi_password": "<stripped>", "psk": "<stripped>",
                        "totp_secret": "<stripped>", "session_token": "<stripped>", "kiln_sid": "<stripped>", "ok": 1}
    assert out["l"] == [{"api_key": "<stripped>", "zone": 2}] and out["bypass"] is True
    assert src["a"]["password"] == "x"  # input untouched


def test_poll_jsonl_never_contains_credentials(fake, tmp_path):
    fake.require_auth = True
    lg = make_logger(fake, tmp_path)
    lg.run(once=True)
    for name in os.listdir(tmp_path / "run"):
        assert "not-a-real-password" not in open(tmp_path / "run" / name, encoding="utf-8", errors="replace").read()


def test_restart_appends(fake, tmp_path):
    make_logger(fake, tmp_path).run(once=True)
    first = open(tmp_path / "run" / "poll.jsonl", encoding="utf-8").read()
    make_logger(fake, tmp_path).run(once=True)
    d = tmp_path / "run"
    second = open(d / "poll.jsonl", encoding="utf-8").read()
    assert second.startswith(first) and len(lines(d / "poll.jsonl")) == 2
    rows = open(d / "readings.csv", encoding="utf-8").read().splitlines()
    assert len(rows) == 3 and rows[0].startswith("time_iso")
    assert (d / "snapshot_start_2.json").exists() and (d / "snapshot_start.json").exists()


def test_status_mode_reads_folder_without_network(fake, tmp_path, capsys):
    make_logger(fake, tmp_path).run(once=True)
    fake.requests.clear()
    assert krl.main(["--status", str(tmp_path / "run")]) == 0
    out = capsys.readouterr().out
    assert "run=running" in out and "autotune state=running phase=bringup" in out and "zone 0: temp=43.77" in out
    assert fake.requests == []


def test_status_mode_empty_folder(tmp_path):
    assert "no poll.jsonl" in krl.status_from_folder(str(tmp_path))


def test_existing_capture_parser_reads_poll_jsonl(fake, tmp_path):
    fake.mode["/api/control"] = "500"
    lg = make_logger(fake, tmp_path)
    lg.poll_once()                      # partial line plus nothing else
    fake.mode.clear()
    lg.poll_once()
    rows = hc.parse_http_capture_jsonl(str(tmp_path / "run" / "poll.jsonl"))
    assert len(rows) == 2
    assert rows[1].control is not None and rows[1].status["uptime_s"] == 16487
    assert rows[1].poll.zones is not None or rows[1].poll is not None


def test_cli_requires_host_and_min_period(monkeypatch, tmp_path):
    monkeypatch.delenv("KILNCTL_KILN_HOST", raising=False)
    with pytest.raises(SystemExit):
        krl.main(["--once", "--out", str(tmp_path / "x")])
    with pytest.raises(SystemExit):
        krl.main(["--host", "127.0.0.1:1", "--period", "1", "--out", str(tmp_path / "x")])


def test_cli_once_end_to_end(fake, tmp_path):
    out = tmp_path / "cli"
    assert krl.main(["--host", fake.host, "--once", "--out", str(out)]) == 0
    assert (out / "poll.jsonl").exists() and (out / "snapshot_end.json").exists()
