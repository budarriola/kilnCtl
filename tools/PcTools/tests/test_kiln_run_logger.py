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
        self.login_mode = "ok"    # "ok" or an HTTP status for the login POST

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
                    if fake.login_mode != "ok":
                        self.send_response(int(fake.login_mode))
                        self.send_header("Content-Length", "0")
                        self.end_headers()
                        return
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
    assert r["ct0_amps"] == "0.0"  # a measured zero stays zero
    assert r["z0_zone_amps"] == ""  # no ct_mask in this fake zones configuration: the zone current is unknown, not guessed
    snap = json.load(open(d / "snapshot_start.json", encoding="utf-8"))
    assert "zones" in snap["bodies"] and "watchdog_cfg" in snap["errors"]  # 404 on the fake is recorded, not fatal
    assert {m for m, _ in fake.requests} == {"GET"}


def test_missing_values_are_empty_not_zero(fake, tmp_path):
    fake.bodies["/api/autotune"] = {"state": "idle"}
    fake.bodies["/api/status"] = {k: v for k, v in STATUS.items() if k not in ("ct_current_a", "safety_temp_c")}
    lg = make_logger(fake, tmp_path)
    lg.run(once=True)
    r = list(csv.DictReader(open(tmp_path / "run" / "readings.csv", encoding="utf-8")))[0]
    assert r["ct0_amps"] == "" and r["z0_zone_amps"] == "" and r["safety_tc_c"] == "" and r["t_test_taken_c"] == "" and r["est_remaining_s"] == ""


def zcfg(*masks):
    """A zones configuration whose zone i has ct_mask masks[i] (bit c = CT channel c)."""
    return {"zones": [{"index": i, "ct_mask": m, "relay_mask": 1 << i} for i, m in enumerate(masks)]}


def one_row(fake, tmp_path, **kw):
    lg = make_logger(fake, tmp_path, **kw)
    lg.poll_once()
    return lg, list(csv.DictReader(open(lg.paths["readings.csv"], encoding="utf-8")))[0]


def test_zone_amps_follow_the_zone_ct_mask(fake, tmp_path):
    """Owner kiln: zone 0 Top ct_mask 2 (CT1), zone 1 Mid ct_mask 1 (CT0), zone 2 Bottom ct_mask 4 (CT2)."""
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[14.34, 13.38, 14.68])
    fake.bodies["/api/zones"] = zcfg(2, 1, 4)
    lg, r = one_row(fake, tmp_path)
    assert (r["ct0_amps"], r["ct1_amps"], r["ct2_amps"]) == ("14.34", "13.38", "14.68")
    assert (r["z0_zone_amps"], r["z1_zone_amps"], r["z2_zone_amps"]) == ("13.38", "14.34", "14.68")
    assert lines(tmp_path / "run" / "poll.jsonl")[0]["ct_mask"] == [2, 1, 4]


def test_ct_mask_not_the_relay_numbers_and_zone_order_differs(fake, tmp_path):
    """ct_channel_map zone[] holds RELAY indices; the logger must not read it. Zone 0 uses relay 3 and channel 2, zone 1 relay 0 and channel 0 (relay index 0 in use)."""
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[11.0, 12.0, 13.0])
    fake.bodies["/api/zones/ct_channel_map"] = {"mask": 7, "zone": [3, 2, 1], "relay": [3, 2, 1]}  # would map CT0 to zone 3 if read as zone numbers
    fake.bodies["/api/zones"] = {"zones": [{"index": 0, "ct_mask": 4, "relay_mask": 8}, {"index": 1, "ct_mask": 1, "relay_mask": 1}, {"index": 2, "ct_mask": 2, "relay_mask": 2}]}
    lg, r = one_row(fake, tmp_path)
    assert (r["z0_zone_amps"], r["z1_zone_amps"], r["z2_zone_amps"]) == ("13.0", "11.0", "12.0")


def test_two_channels_on_one_zone_sum_like_the_device(fake, tmp_path):
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[7.0, 6.0, 14.68])
    fake.bodies["/api/zones"] = zcfg(3, 0, 4)  # zone 0 = CT0 + CT1; zone 1 has no channel
    lg, r = one_row(fake, tmp_path)
    assert float(r["z0_zone_amps"]) == pytest.approx(13.0) and r["z2_zone_amps"] == "14.68" and r["z1_zone_amps"] == ""


def test_channel_in_no_zone_mask_is_raw_only(fake, tmp_path):
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[7.0, 6.0, 14.68])
    fake.bodies["/api/zones"] = zcfg(1, 4, 0)  # CT1 belongs to no zone
    lg, r = one_row(fake, tmp_path)
    assert r["ct1_amps"] == "6.0" and r["z0_zone_amps"] == "7.0" and r["z1_zone_amps"] == "14.68" and r["z2_zone_amps"] == ""


def test_missing_zones_configuration_leaves_zone_amps_empty_with_warning(fake, tmp_path):
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[14.34, 13.38, 14.68])
    fake.bodies["/api/zones"] = {"zones": "none"}
    fake.bodies["/api/zones/ct_channel_map"] = {"mask": 7, "zone": [2, 1, 3]}  # must not be used as a fallback
    lg, r = one_row(fake, tmp_path, slow_every=1)
    lg.poll_once()
    assert r["ct1_amps"] == "13.38" and r["z0_zone_amps"] == "" and r["z1_zone_amps"] == "" and r["z2_zone_amps"] == ""
    ev = open(tmp_path / "run" / "events.log", encoding="utf-8").read()
    assert ev.count("WARNING zones configuration unavailable") == 1


def test_mask_reading_missing_leaves_zone_cell_empty(fake, tmp_path):
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[7.0, None, 14.68])
    fake.bodies["/api/zones"] = zcfg(3, 0, 4)
    lg, r = one_row(fake, tmp_path)
    assert r["z0_zone_amps"] == "" and r["z2_zone_amps"] == "14.68"


def test_ct_mask_change_is_picked_up_and_logged(fake, tmp_path):
    fake.bodies["/api/status"] = dict(STATUS, ct_current_a=[14.34, 13.38, 14.68])
    fake.bodies["/api/zones"] = zcfg(2, 1, 4)
    lg = make_logger(fake, tmp_path, slow_every=1)
    lg.poll_once()
    fake.bodies["/api/zones"] = zcfg(1, 2, 4)
    lg.poll_once()
    rows = list(csv.DictReader(open(tmp_path / "run" / "readings.csv", encoding="utf-8")))
    assert rows[0]["z0_zone_amps"] == "13.38" and rows[1]["z0_zone_amps"] == "14.34"
    assert "zone ct_mask changed" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def _old_header_file(d):
    d.mkdir(parents=True, exist_ok=True)
    f = d / "readings.csv"
    f.write_bytes(b"time_iso,elapsed_s,z0_amps\r\n2026-12-24T00:00:00Z,0.0,1.0\r\n")
    return f


def test_matching_header_appends(fake, tmp_path):
    lg = make_logger(fake, tmp_path)
    lg.poll_once()
    lg.close()
    lg = make_logger(fake, tmp_path)
    lg.poll_once()
    lg.close()
    assert not (tmp_path / "run" / "readings_2.csv").exists()
    assert len(list(csv.DictReader(open(tmp_path / "run" / "readings.csv", encoding="utf-8")))) == 2


def test_differing_header_starts_new_file_and_keeps_old_bytes(fake, tmp_path):
    old = _old_header_file(tmp_path / "run")
    before = old.read_bytes()
    lg = make_logger(fake, tmp_path)
    lg.poll_once()
    lg.close()
    assert old.read_bytes() == before
    new = tmp_path / "run" / "readings_2.csv"
    rows = list(csv.DictReader(open(new, encoding="utf-8")))
    assert len(rows) == 1 and list(rows[0].keys()) == krl.CSV_HEADER
    assert "different header" in open(tmp_path / "run" / "events.log", encoding="utf-8").read()


def test_second_restart_appends_to_newest_file(fake, tmp_path):
    old = _old_header_file(tmp_path / "run")
    before = old.read_bytes()
    for _ in range(2):
        lg = make_logger(fake, tmp_path)
        lg.poll_once()
        lg.close()
    assert old.read_bytes() == before and not (tmp_path / "run" / "readings_3.csv").exists()
    assert len(list(csv.DictReader(open(tmp_path / "run" / "readings_2.csv", encoding="utf-8")))) == 2
    assert open(tmp_path / "run" / "events.log", encoding="utf-8").read().count("different header") == 1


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


# ---------------------------------------------------------------- login safety
def _clocked_logger(fake, tmp_path, **kw):
    now = {"t": 1000.0}
    client = krl.KilnReadClient(fake.host, timeout=0.5, clock=lambda: now["t"])
    lg = krl.RunLogger(client, str(tmp_path / "run"), period_s=0.01, sleep=lambda s: None, **kw)
    return lg, client, now


def _events(tmp_path):
    with open(tmp_path / "run" / "events.log", encoding="utf-8") as fh:
        return fh.read()


@pytest.mark.parametrize("mode", ["401", "403", "429"])
def test_rejected_login_latches_after_one_request(fake, tmp_path, mode):
    fake.require_auth = True
    fake.login_mode = mode
    lg, client, now = _clocked_logger(fake, tmp_path)
    for _ in range(720):              # 2 hours at 10 s
        now["t"] += 10.0
        lg.poll_once()
    assert fake.logins == 1
    assert _events(tmp_path).count("login disabled for this run") == 1
    assert client.session_state() == "login-disabled"
    assert "not-a-real-password" not in _events(tmp_path)


def test_latched_401_keeps_other_paths_and_no_backoff(fake, tmp_path):
    fake.require_auth = True
    fake.login_mode = "401"
    lg, client, now = _clocked_logger(fake, tmp_path)
    open_paths = {"/api/profile_exec"}
    orig = fake.handler

    # Make one path open by making the fake skip auth for it.
    def handler():
        H = orig()
        base = H._do

        def _do(self, method):
            if self.path.split("?")[0] in open_paths:
                saved = fake.require_auth
                fake.require_auth = False
                try:
                    return base(self, method)
                finally:
                    fake.require_auth = saved
            return base(self, method)
        H._do = _do
        return H
    fake.handler = handler
    srv = ThreadingHTTPServer(("127.0.0.1", 0), fake.handler())
    srv.daemon_threads = True
    threading.Thread(target=srv.serve_forever, daemon=True).start()
    client.origin = f"http://127.0.0.1:{srv.server_address[1]}"
    try:
        oks = []
        for _ in range(62):
            now["t"] += 10.0
            oks.append(lg.poll_once())
        rows = lines(tmp_path / "run" / "poll.jsonl")
        # open endpoint recorded every cycle even though others are denied
        assert sum(1 for r in rows if "exec" in r) == 62
        assert all("errors" in r for r in rows[:1])
        assert fake.logins == 1
        # denied paths retried only every 30th cycle: 3 attempts (cycles 1, 31, 61) at most
        status_gets = [1 for m, p in fake.requests if m == "GET" and p == "/api/control"]
        assert len(status_gets) <= 3
        assert lg.fail_streak == 0
    finally:
        srv.shutdown()
        srv.server_close()


def test_missing_credentials_send_no_login(fake, tmp_path, monkeypatch):
    monkeypatch.delenv(http_auth.USERNAME_ENV)
    monkeypatch.delenv(http_auth.PASSWORD_ENV)
    fake.require_auth = True
    lg, client, now = _clocked_logger(fake, tmp_path)
    for _ in range(5):
        now["t"] += 10.0
        lg.poll_once()
    assert fake.logins == 0
    assert [p for m, p in fake.requests if m == "POST"] == []
    assert _events(tmp_path).count("login disabled for this run") == 1
    assert "not set in the environment" in _events(tmp_path)


def test_three_network_failures_slow_the_spacing_and_success_clears(tmp_path, monkeypatch):
    calls = []
    mode = {"fail": True}

    def fake_login(origin, timeout=None, password_override=None):
        calls.append(1)
        if mode["fail"]:
            raise http_auth.HttpAuthError("POST x/api/auth/login failed: URLError: timed out")
        return "sidX"
    monkeypatch.setattr(http_auth, "login", fake_login)
    now = {"t": 0.0}
    c = krl.KilnReadClient("127.0.0.1:1", clock=lambda: now["t"])
    for _ in range(3):
        now["t"] += 61
        with pytest.raises(krl.PollError):
            c._relogin_and_get("/api/status")
    assert len(calls) == 3 and not c.login_disabled
    now["t"] += 61                      # 1 min is no longer enough
    with pytest.raises(krl.PollError):
        c._relogin_and_get("/api/status")
    assert len(calls) == 3
    now["t"] += 600
    mode["fail"] = False
    monkeypatch.setattr(c, "_get", lambda path: (200, b"{}"))
    assert c._relogin_and_get("/api/status")[0] == 200
    assert c.net_fail_streak == 0 and c.session_state() == "logged-in"
    assert len(calls) == 4


def test_session_expiry_relogin_still_works(fake, tmp_path):
    test_relogin_at_most_once_per_minute(fake, tmp_path)


def test_status_line_and_status_mode_show_session(fake, tmp_path, capsys):
    fake.require_auth = True
    lines_out = []
    client = krl.KilnReadClient(fake.host, timeout=0.5)
    lg = krl.RunLogger(client, str(tmp_path / "run"), period_s=0.01, sleep=lambda s: None, echo=lines_out.append)
    lg.poll_once()
    assert "session=logged-in" in lines_out[-1]
    krl.main(["--status", str(tmp_path / "run")])
    assert "session: logged-in" in capsys.readouterr().out


def test_never_calls_logout(fake, tmp_path, monkeypatch):
    monkeypatch.setattr(http_auth, "logout", lambda *a, **k: pytest.fail("logout called"))
    fake.require_auth = True
    make_logger(fake, tmp_path).run(once=True)
    assert all(p != http_auth.LOGOUT_PATH for m, p in fake.requests)


def test_raw_channel_temps_logged_while_idle():
    """Idle kiln: the executor reports no zones, so the zone columns are empty; the raw channel
    readings from /api/status must still be in the table (invalid channels stay empty)."""
    rec = {"t": 1000.0, "status": {"channels": [
        {"channel": 0, "temp_c": 0.0, "valid": False},
        {"channel": 1, "temp_c": 8.33, "valid": True},
        {"channel": 2, "temp_c": 5.75, "valid": True},
        {"channel": 7, "temp_c": 99.0, "valid": True}], "safety_temp_c": 8.34},
        "exec": {"state": "idle", "zones": []}}
    row = krl.build_csv_row(rec, 0.0, 0.0, 0)
    assert row["z0_temp_c"] is None and row["z1_temp_c"] is None
    assert row["ch0_temp_c"] is None
    assert row["ch1_temp_c"] == 8.33 and row["ch2_temp_c"] == 5.75
    assert row["safety_tc_c"] == 8.34
    assert krl.CSV_HEADER[-3:] == ["ch0_temp_c", "ch1_temp_c", "ch2_temp_c"]
