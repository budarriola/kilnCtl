#!/usr/bin/env python3
"""kiln_run_logger.py -- read-only run logger for a real kiln (docs/KILN_RUN_LOGGER.md).

Polls a fixed set of GET endpoints over HTTP and writes a run folder
(``poll.jsonl``, ``readings.csv``, ``events.log``, ``snapshot_start.json``,
``snapshot_end.json``). It never changes kiln state. A restart that finds a different
CSV header writes ``readings_2.csv`` (then ``_3`` ...) instead of mixing columns: a run may be split over several files.

SAFETY. Every request goes through :meth:`KilnReadClient.request`, which
refuses any method but GET and any path not in :data:`POLL_PATHS` /
:data:`SNAPSHOT_PATHS` / :data:`TRACE_PATHS`. The one exception is the
login POST the firmware's web auth needs, which is issued by
``http_auth.login`` (the repo's existing client code) and only when a GET
answered 401, at most once per ``relogin_interval_s``. Credentials come
from KILNCTL_WEB_USERNAME / KILNCTL_WEB_PASSWORD only and are never
written anywhere.

Run:  python -m kilnctrl.kiln_run_logger --host <ip> [--period 10] [--out DIR]
"""
from __future__ import annotations

import argparse
import csv
import datetime
import json
import os
import re
import signal
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from typing import Any, Callable, Optional

from . import http_auth

#: Endpoints read every cycle, in this order (one request at a time).
#: key in poll.jsonl -> path. Handler files are listed in docs/KILN_RUN_LOGGER.md.
POLL_PATHS = {
    "status": "/api/status",
    "exec": "/api/profile_exec",
    "control": "/api/control",
    "autotune": "/api/autotune",
}
#: Slower endpoints, read every ``slow_every`` cycles.
SLOW_PATHS = {
    "safety": "/api/thermo/faults",
    "board_temps": "/api/board_temps",
    "zones_diag": "/api/zones_diag",
}
#: Configuration endpoints read once at start and once at the end.
SNAPSHOT_PATHS = {
    "zones": "/api/zones",
    "watchdog_cfg": "/api/watchdog_cfg",
    "ramp_assist": "/api/ramp_assist",
    "safety_commissioning": "/api/safety/commissioning",
    "rate_guard_auto": "/api/safety/rate_guard/auto",
    "aux_outputs": "/api/aux_outputs",
    "ct_channel_map": "/api/zones/ct_channel_map",
    "setup_progress": "/api/setup/progress",
    "readiness": "/api/readiness",
    "sim": "/api/sim",
    "boot_guard": "/api/boot_guard",
    "status": "/api/status",
    "autotune": "/api/autotune",
}
#: Extra endpoints read only in the end snapshot.
END_ONLY_PATHS = {"autotune_matrix": "/api/autotune/matrix"}
#: Large text endpoint saved once at the end (autotune trace).
TRACE_PATHS = {"autotune_trace_csv": "/api/autotune/trace.csv"}

ALLOWED_PATHS = frozenset(
    list(POLL_PATHS.values()) + list(SLOW_PATHS.values()) + list(SNAPSHOT_PATHS.values())
    + list(END_ONLY_PATHS.values()) + list(TRACE_PATHS.values())
)

MIN_PERIOD_S = 5.0
REQUEST_TIMEOUT_S = 5.0
BACKOFF_STEPS_S = (10.0, 20.0, 40.0, 60.0)
RELOGIN_INTERVAL_S = 60.0
#: After this many consecutive network-failed login attempts the spacing grows to SLOW_RELOGIN_INTERVAL_S.
NET_FAIL_LIMIT = 3
SLOW_RELOGIN_INTERVAL_S = 600.0
#: A path that keeps answering 401 with login disabled is retried every this many cycles.
DENIED_RETRY_CYCLES = 30
GAP_EVENT_S = 60.0
MAX_ERR_BODY = 2000
MAX_TRACE_BYTES = 4 * 1024 * 1024
ZONES = 3


class RefusedRequest(Exception):
    """A request that is not an allowed read-only GET."""


class LoginDisabledError(Exception):
    """A GET answered 401 and this run may not log in (latch set)."""

    def __init__(self, endpoint: str):
        super().__init__(f"{endpoint}: needs login, login disabled")
        self.endpoint = endpoint
        self.msg = "needs login, login disabled"


class PollError(Exception):
    def __init__(self, endpoint: str, msg: str):
        super().__init__(f"{endpoint}: {msg}")
        self.endpoint = endpoint
        self.msg = msg


# ---------------------------------------------------------------- secrets
_SECRET_KEY = re.compile(
    r"(^|_)(pass(word|wd|phrase)?|psk|secret|token|totp|cookie|salt|hash|credentials?|apikey|api_key|private_key|sid|"
    r"wifi_pass\w*)($|_)", re.I)


def strip_secrets(obj: Any) -> Any:
    """Copy of ``obj`` with the value of every secret-looking key replaced by ``"<stripped>"``."""
    if isinstance(obj, dict):
        return {k: ("<stripped>" if _SECRET_KEY.search(str(k)) else strip_secrets(v)) for k, v in obj.items()}
    if isinstance(obj, list):
        return [strip_secrets(v) for v in obj]
    return obj


# ---------------------------------------------------------------- client
class KilnReadClient:
    """The single request wrapper. GET of an allowed path only."""

    def __init__(self, host: str, timeout: float = REQUEST_TIMEOUT_S,
                 relogin_interval_s: float = RELOGIN_INTERVAL_S,
                 clock: Callable[[], float] = time.monotonic):
        host = host.strip()
        if "://" not in host:
            host = "http://" + host
        self.origin = host.rstrip("/")
        self.timeout = timeout
        self.relogin_interval_s = relogin_interval_s
        self._clock = clock
        self._last_login_attempt: Optional[float] = None
        self.cookie: Optional[str] = None
        self.relogins = 0
        self.login_disabled = False
        self.login_disabled_reason = ""
        self.net_fail_streak = 0
        self.pending_events: "list[str]" = []

    def session_state(self) -> str:
        if self.login_disabled:
            return "login-disabled"
        return "logged-in" if self.cookie else "anonymous"

    def _disable_login(self, reason: str) -> None:
        self.login_disabled = True
        self.login_disabled_reason = reason
        self.pending_events.append(f"login disabled for this run: {reason}")

    def request(self, method: str, path: str) -> "tuple[int, bytes]":
        if str(method).upper() != "GET":
            raise RefusedRequest(f"method {method!r} refused: read-only logger")
        if path not in ALLOWED_PATHS:
            raise RefusedRequest(f"path {path!r} refused: not in the read-only allowlist")
        try:
            return self._get(path)
        except urllib.error.HTTPError as exc:
            if exc.code != 401:
                return exc.code, self._read_err(exc)
        return self._relogin_and_get(path)

    def get(self, path: str) -> "tuple[int, bytes]":
        return self.request("GET", path)

    @staticmethod
    def _read_err(exc: urllib.error.HTTPError) -> bytes:
        try:
            return exc.read(MAX_ERR_BODY)
        except Exception:  # noqa: BLE001
            return b""
        finally:
            exc.close()

    def _get(self, path: str) -> "tuple[int, bytes]":
        headers = {"Connection": "close", "Accept": "*/*"}
        if self.cookie:
            headers["Cookie"] = f"{http_auth.SESSION_COOKIE_NAME}={self.cookie}"
        req = urllib.request.Request(self.origin + path, method="GET", headers=headers)
        # No system proxy for a LAN kiln.
        opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with opener.open(req, timeout=self.timeout) as resp:
            return resp.status, resp.read(MAX_TRACE_BYTES + 1)

    def _relogin_and_get(self, path: str) -> "tuple[int, bytes]":
        if self.login_disabled:
            raise LoginDisabledError(path)
        try:
            http_auth.credentials()
        except http_auth.HttpAuthError:
            # Missing credentials: latch before any request is sent.
            self._disable_login("credentials not set in the environment (no login was attempted)")
            raise LoginDisabledError(path) from None
        now = self._clock()
        spacing = SLOW_RELOGIN_INTERVAL_S if self.net_fail_streak >= NET_FAIL_LIMIT else self.relogin_interval_s
        spacing = max(spacing, self.relogin_interval_s)
        if self._last_login_attempt is not None and now - self._last_login_attempt < spacing:
            raise PollError(path, f"HTTP 401 and a login was already attempted less than {spacing:.0f} s ago")
        self._last_login_attempt = now
        try:
            self.cookie = http_auth.login(self.origin, self.timeout)
        except http_auth.HttpAuthError as exc:
            msg = str(exc)
            m = re.search(r"was refused: HTTP (\d+)", msg)
            if m and 400 <= int(m.group(1)) < 500:
                self._disable_login(f"the kiln rejected the login (HTTP {m.group(1)})")
                raise LoginDisabledError(path) from None
            if "returned no" in msg and "cookie" in msg:
                self._disable_login("the kiln answered the login without a session cookie")
                raise LoginDisabledError(path) from None
            # Network error (or a 5xx): not a rejection, but rate-limited harder after repeats.
            self.net_fail_streak += 1
            raise PollError(path, f"login failed: {msg}") from None
        self.net_fail_streak = 0
        self.relogins += 1
        try:
            return self._get(path)
        except urllib.error.HTTPError as exc:
            return exc.code, self._read_err(exc)


def _num(v: Any) -> Any:
    if isinstance(v, bool) or v is None:
        return None
    if isinstance(v, (int, float)):
        return v
    return None


def _find_own_setpoints(obj: Any, out: "dict[int, Any]") -> None:
    if isinstance(obj, dict):
        if "own_setpoint_c" in obj and "zone" in obj and isinstance(obj["zone"], int):
            out[obj["zone"]] = obj["own_setpoint_c"]
        for v in obj.values():
            _find_own_setpoints(v, out)
    elif isinstance(obj, list):
        for v in obj:
            _find_own_setpoints(v, out)


def _zone_map(body: Any) -> "dict[int, dict]":
    out: dict[int, dict] = {}
    if isinstance(body, dict) and isinstance(body.get("zones"), list):
        for z in body["zones"]:
            if isinstance(z, dict) and isinstance(z.get("zone"), int) and "actual_c" in z:
                out[z["zone"]] = z
    return out


CSV_HEADER = (
    ["time_iso", "elapsed_s"]
    + [f"z{i}_{f}" for i in range(ZONES) for f in
       ("temp_c", "setpoint_c", "duty", "relay_on", "zone_amps", "mode", "faulted", "heat_blocked")]
    + ["safety_tc_c", "enclosure_c", "power_w", "run_state", "segment", "segment_count", "target_c",
       "exec_elapsed_s", "ramp_lock_held", "ramp_lock_lagging_mask", "weak_release_mask",
       "exec_fault_reason", "exec_fault_guard",
       "at_state", "at_phase", "at_sub_phase", "at_flags", "at_flag_names", "at_zone", "at_actual_c", "at_duty",
       "t_test_stated_c", "t_test_taken_c", "est_remaining_s",
       "trip_reason", "trip_reason_words", "trip_mask", "warn_mask", "safety_state", "heat_block_sources",
       "zone_blocked_mask", "link_age_ms", "link_frames_bad",
       "heap_free", "heap_min_free", "heap_spiram_free", "uptime_s", "reset_reason", "fw_version",
       "latency_s", "cycle_errors"]
    # Raw CT channel currents, indexed by CT channel (NOT by zone). z{i}_zone_amps above is the zone's own current: the sum of the channels in
    # that zone's ct_mask (zones configuration; bit c = CT channel c), as the device sums them; before 2026-12-24 the column z{i}_amps held ct_current_a[i], i.e. CT channel i, which the device maps to
    # a different zone (CT0 = Mid, CT1 = Top on the owner's kiln): a run log older than that needs the map in its snapshot_start.json.
    + [f"ct{i}_amps" for i in range(ZONES)]
    # Raw thermocouple channel readings from /api/status, always present (also while idle, when the
    # executor reports no zones). Appended last so older readers of the table keep their columns.
    + [f"ch{i}_temp_c" for i in range(ZONES)]
)


def ct_masks_from_zones(body: Any) -> "Optional[list[int]]":
    """Per log zone i (device zone index i), the CT channels that zone measures, from the zones configuration (/api/zones, `zones[].ct_mask`).
    Bit c of ct_mask is CT channel c = status ct_current_a[c] (zone_sweep_hw_sample_current, zones_current_sweep_engine.c: `if (ctmask & (1u << c))
    live_a += st.current_a[c]`; guard3_ct_probe_snap, profile_executor.c, sums the same way). /api/zones/ct_channel_map zone[] is NOT used: it holds
    RELAY indices (zones_http.c), not zone numbers. A zone absent from the list gets mask 0; None when the body has no usable zone list."""
    zl = body.get("zones") if isinstance(body, dict) else None
    if not isinstance(zl, list) or not zl:
        return None
    out = [0] * ZONES
    seen = False
    for pos, z in enumerate(zl):
        if not isinstance(z, dict):
            continue
        idx = z.get("index", pos)
        m = z.get("ct_mask")
        if isinstance(idx, int) and not isinstance(idx, bool) and 0 <= idx < ZONES and isinstance(m, int) and not isinstance(m, bool):
            out[idx] = m & ((1 << ZONES) - 1)
            seen = True
    return out if seen else None


def build_csv_row(rec: dict, elapsed_s: float, latency_s: float, cycle_errors: int) -> "dict[str, Any]":
    """Flatten one poll record to a CSV row. Missing values stay None (empty cell)."""
    iso = datetime.datetime.fromtimestamp(rec["t"], tz=datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    row: dict[str, Any] = {k: None for k in CSV_HEADER}
    row["time_iso"] = iso
    row["elapsed_s"] = round(elapsed_s, 1)
    ex = rec.get("exec") if isinstance(rec.get("exec"), dict) else {}
    st = rec.get("status") if isinstance(rec.get("status"), dict) else {}
    ct = rec.get("control") if isinstance(rec.get("control"), dict) else {}
    at = rec.get("autotune") if isinstance(rec.get("autotune"), dict) else {}
    zones = _zone_map(ex) or _zone_map(ct)
    zctl = _zone_map(ct)
    sps: dict[int, Any] = {}
    _find_own_setpoints(ex, sps)
    amps = st.get("ct_current_a") if isinstance(st.get("ct_current_a"), list) else []
    for i in range(ZONES):
        z = zones.get(i) or zctl.get(i)
        if z:
            if z.get("actual_valid", True):
                row[f"z{i}_temp_c"] = _num(z.get("actual_c"))
            row[f"z{i}_duty"] = _num(z.get("duty"))
            row[f"z{i}_relay_on"] = z.get("relay_on") if isinstance(z.get("relay_on"), bool) else None
            row[f"z{i}_mode"] = z.get("control_mode")
            row[f"z{i}_faulted"] = z.get("faulted") if isinstance(z.get("faulted"), bool) else None
            row[f"z{i}_heat_blocked"] = z.get("heat_blocked") if isinstance(z.get("heat_blocked"), bool) else None
            sp = _num(z.get("own_setpoint_c")) if "own_setpoint_c" in z else None
            if sp is None:
                sp = _num(sps.get(i))
            if sp is None:
                sp = _num(ex.get("target_c"))
            row[f"z{i}_setpoint_c"] = sp
    cms = rec.get("ct_mask")
    for ch in range(min(ZONES, len(amps))):
        row[f"ct{ch}_amps"] = _num(amps[ch])
    if isinstance(cms, list):
        # per-zone current = sum of the channels in the zone's ct_mask, as the device does; a missing reading in the mask leaves the cell empty
        for zi in range(min(ZONES, len(cms))):
            chs = [c for c in range(ZONES) if isinstance(cms[zi], int) and cms[zi] & (1 << c)]
            vals = [_num(amps[c]) if c < len(amps) else None for c in chs]
            if chs and all(v is not None for v in vals):
                row[f"z{zi}_zone_amps"] = sum(vals)
    chans = st.get("channels") if isinstance(st.get("channels"), list) else []
    for c in chans:
        if (isinstance(c, dict) and isinstance(c.get("channel"), int) and 0 <= c["channel"] < ZONES
                and c.get("valid") is True):
            row[f"ch{c['channel']}_temp_c"] = _num(c.get("temp_c"))
    row["safety_tc_c"] = _num(st.get("safety_temp_c"))
    row["enclosure_c"] = _num(st.get("enclosure_temp_c"))
    row["power_w"] = _num(st.get("power_w"))
    row["run_state"] = ex.get("state")
    row["segment"] = ex.get("segment_index")
    row["segment_count"] = ex.get("segment_count")
    row["target_c"] = _num(ex.get("target_c"))
    row["exec_elapsed_s"] = _num(ex.get("elapsed_s"))
    row["ramp_lock_held"] = ex.get("ramp_lock_held") if isinstance(ex.get("ramp_lock_held"), bool) else None
    row["ramp_lock_lagging_mask"] = ex.get("ramp_lock_lagging_mask")
    row["weak_release_mask"] = ex.get("weak_release_mask")
    row["exec_fault_reason"] = ex.get("fault_reason") or None
    row["exec_fault_guard"] = ex.get("fault_guard")
    row["at_state"] = at.get("state")
    row["at_phase"] = at.get("az_phase_name")
    row["at_sub_phase"] = at.get("sub_phase")
    row["at_flags"] = at.get("az_flags")
    names = at.get("az_flag_names")
    row["at_flag_names"] = "|".join(str(n) for n in names) if isinstance(names, list) else None
    row["at_zone"] = at.get("zone")
    row["at_actual_c"] = _num(at.get("actual_c")) if at.get("actual_valid") else None
    row["at_duty"] = _num(at.get("duty"))
    row["t_test_stated_c"] = _num(at.get("t_test_stated_c"))
    row["t_test_taken_c"] = _num(at.get("t_test_c"))
    row["est_remaining_s"] = _num(at.get("est_remaining_s"))
    row["trip_reason"] = st.get("diag_trip_reason")
    row["trip_reason_words"] = st.get("diag_trip_reason_words")
    row["trip_mask"] = st.get("diag_trip_mask")
    row["warn_mask"] = st.get("diag_warn_mask")
    row["safety_state"] = st.get("diag_state")
    row["heat_block_sources"] = st.get("heat_block_sources")
    row["zone_blocked_mask"] = st.get("zone_blocked_mask")
    row["link_age_ms"] = st.get("diag_age_ms")
    row["link_frames_bad"] = st.get("diag_context_frames_bad")
    hi = st.get("heap_internal") if isinstance(st.get("heap_internal"), dict) else {}
    hs = st.get("heap_spiram") if isinstance(st.get("heap_spiram"), dict) else {}
    row["heap_free"] = hi.get("free")
    row["heap_min_free"] = hi.get("min_free")
    row["heap_spiram_free"] = hs.get("free")
    row["uptime_s"] = st.get("uptime_s")
    row["reset_reason"] = st.get("reset_reason")
    row["fw_version"] = st.get("fw_version")
    row["latency_s"] = round(latency_s, 3)
    row["cycle_errors"] = cycle_errors
    return row


# ---------------------------------------------------------------- events
class EventTracker:
    """Turns successive records into human-readable change lines."""

    def __init__(self) -> None:
        self.prev: dict[str, Any] = {}
        self.last_ok_t: Optional[float] = None
        self.was_active = False
        self.seen_active = False
        self.ended = False

    @staticmethod
    def active(rec: dict) -> bool:
        ex = rec.get("exec") if isinstance(rec.get("exec"), dict) else {}
        at = rec.get("autotune") if isinstance(rec.get("autotune"), dict) else {}
        run = ex.get("state") in ("running", "paused")
        tune = at.get("state") not in (None, "idle", "done", "aborted", "")
        return bool(run or tune)

    def update(self, rec: dict) -> "list[str]":
        ev: list[str] = []
        t = rec["t"]
        if self.last_ok_t is not None and t - self.last_ok_t > GAP_EVENT_S:
            ev.append(f"polling gap of {t - self.last_ok_t:.0f} s")
        self.last_ok_t = t
        ex = rec.get("exec") if isinstance(rec.get("exec"), dict) else {}
        st = rec.get("status") if isinstance(rec.get("status"), dict) else {}
        at = rec.get("autotune") if isinstance(rec.get("autotune"), dict) else {}
        cur: dict[str, Any] = {}
        if ex:
            cur["run state"] = ex.get("state")
            cur["run segment"] = ex.get("segment_index")
            cur["run fault"] = ex.get("fault_reason") or None
            cur["run fault guard"] = ex.get("fault_guard")
            cur["ramp lock held"] = ex.get("ramp_lock_held")
            cur["weak release mask"] = ex.get("weak_release_mask")
            for z in (ex.get("zones") or []):
                if isinstance(z, dict) and "zone" in z:
                    cur[f"zone {z['zone']} faulted"] = z.get("faulted")
                    cur[f"zone {z['zone']} heat blocked"] = z.get("heat_blocked")
        if at:
            cur["autotune state"] = at.get("state")
            cur["autotune phase"] = at.get("az_phase_name")
            cur["autotune sub phase"] = at.get("sub_phase")
            cur["t_test taken"] = at.get("t_test_c")
            cur["t_test stated"] = at.get("t_test_stated_c")
        if st:
            cur["trip reason"] = st.get("diag_trip_reason_words") if st.get("diag_trip_reason") else None
            cur["trip mask"] = st.get("diag_trip_mask")
            cur["warn mask"] = st.get("diag_warn_mask")
            cur["safety state"] = st.get("diag_state")
            cur["heat block sources"] = st.get("heat_block_sources")
            cur["zone blocked mask"] = st.get("zone_blocked_mask")
        for k, v in cur.items():
            if k in self.prev and self.prev[k] != v:
                ev.append(f"{k}: {self.prev[k]} -> {v}".replace("->", "to"))
            elif k not in self.prev and v not in (None, False, 0, "idle"):
                ev.append(f"{k}: {v}")
        # autotune flags set/cleared
        if at:
            flags = set(at.get("az_flag_names") or [])
            old = self.prev.get("_flags")
            if old is not None:
                for f in sorted(flags - old):
                    ev.append(f"autotune flag set: {f}")
                for f in sorted(old - flags):
                    ev.append(f"autotune flag cleared: {f}")
            elif flags:
                ev.append("autotune flags: " + ", ".join(sorted(flags)))
            cur["_flags"] = flags
        # reboot
        up = st.get("uptime_s")
        if isinstance(up, (int, float)):
            pu = self.prev.get("_uptime")
            if isinstance(pu, (int, float)) and up < pu:
                ev.append(f"REBOOT: uptime went from {pu} to {up} s, reset reason {st.get('reset_reason')}")
            cur["_uptime"] = up
        for k, v in list(self.prev.items()):
            if k not in cur and k.startswith("_"):
                cur[k] = v
        for k, v in self.prev.items():
            cur.setdefault(k, v)
        self.prev = cur
        a = self.active(rec)
        if a:
            self.seen_active = True
        self.ended = self.was_active and not a
        self.was_active = a
        return ev


# ---------------------------------------------------------------- logger
class RunLogger:
    def __init__(self, client: KilnReadClient, out_dir: str, period_s: float = 10.0,
                 slow_every: int = 6, backoff_steps: "tuple[float, ...]" = BACKOFF_STEPS_S,
                 sleep: Callable[[float], None] = time.sleep, wall: Callable[[], float] = time.time,
                 monotonic: Callable[[], float] = time.monotonic, echo: Optional[Callable[[str], None]] = None):
        self.client = client
        self.out_dir = out_dir
        self.period_s = period_s
        self.slow_every = max(1, slow_every)
        self.backoff_steps = backoff_steps
        self._sleep = sleep
        self._wall = wall
        self._mono = monotonic
        self._echo = echo or (lambda s: None)
        self.cycle = 0
        self.fail_streak = 0
        self.error_count = 0
        self.tracker = EventTracker()
        self.t0: Optional[float] = None
        self._last_relogins = 0
        self.ct_mask: "Optional[list[int]]" = None  # per zone: ct_mask (bit = CT channel), from the zones configuration
        self._warned_no_ct_mask = False
        self._pending_start_events: "list[str]" = []
        self._denied_until: "dict[str, int]" = {}
        self._end_written = False
        os.makedirs(out_dir, exist_ok=True)
        self.paths = {n: os.path.join(out_dir, n) for n in
                      ("poll.jsonl", "readings.csv", "events.log", "snapshot_start.json", "snapshot_end.json",
                       "autotune_trace_end.csv")}
        self._poll = open(self.paths["poll.jsonl"], "a", encoding="utf-8")
        self.paths["readings.csv"] = self._pick_csv(out_dir)
        new_csv = not os.path.exists(self.paths["readings.csv"]) or os.path.getsize(self.paths["readings.csv"]) == 0
        self._csv_fh = open(self.paths["readings.csv"], "a", encoding="utf-8", newline="")
        self._csv = csv.DictWriter(self._csv_fh, fieldnames=CSV_HEADER)
        if new_csv:
            self._csv.writeheader()
            self._csv_fh.flush()
        self._events = open(self.paths["events.log"], "a", encoding="utf-8")
        for line in self._pending_start_events:
            self.event(line)

    # -- files
    def _pick_csv(self, out_dir: str) -> str:
        """readings.csv, or the newest readings_N.csv, when its header is the one this version writes; otherwise the next free numbered
        name (never append rows to a differing header, never touch the old file). The reason is logged once the event log is open."""
        want = ",".join(CSV_HEADER)
        names = ["readings.csv"] + [f"readings_{n}.csv" for n in range(2, 1000) if os.path.exists(os.path.join(out_dir, f"readings_{n}.csv"))]
        cur = os.path.join(out_dir, names[-1])
        if not os.path.exists(cur) or os.path.getsize(cur) == 0:
            return cur
        with open(cur, "r", encoding="utf-8", newline="") as fh:
            have = fh.readline().rstrip("\r\n")
        if have == want:
            return cur
        n = len(names) + 1
        while os.path.exists(os.path.join(out_dir, f"readings_{n}.csv")):
            n += 1
        new = os.path.join(out_dir, f"readings_{n}.csv")
        self._pending_start_events.append(f"{names[-1]} has a different header than this logger version ({len(have.split(','))} vs {len(CSV_HEADER)} columns): "
                                          f"left untouched, rows go to {os.path.basename(new)}")
        return new

    def close(self) -> None:
        for fh in (self._poll, self._csv_fh, self._events):
            try:
                fh.close()
            except Exception:  # noqa: BLE001
                pass

    def _set_ct_mask(self, body: Any, where: str) -> None:
        """Adopt the zones configuration's ct_masks; a change is logged (later rows use the new masks). Without a usable zones
        configuration the per-zone current columns stay empty (a guessed mapping would put wrong amps on a zone) and one warning is logged."""
        cms = ct_masks_from_zones(body)
        if cms is None:
            if self.ct_mask is None and not self._warned_no_ct_mask:
                self._warned_no_ct_mask = True
                self.event(f"WARNING zones configuration unavailable ({where}): z*_zone_amps stay empty, raw ct*_amps are still logged")
            return
        if cms == self.ct_mask:
            return
        if self.ct_mask:
            self.event(f"zone ct_mask changed ({where}): {self.ct_mask} -> {cms}")
        self.ct_mask = cms

    def event(self, msg: str) -> None:
        line = f"{datetime.datetime.fromtimestamp(self._wall(), tz=datetime.timezone.utc).strftime('%Y-%m-%dT%H:%M:%SZ')} {msg}"
        self._events.write(line + "\n")
        self._events.flush()

    def _write_poll(self, obj: dict) -> None:
        self._poll.write(json.dumps(obj, separators=(",", ":")) + "\n")
        self._poll.flush()

    # -- reads
    def _fetch_json(self, key: str, path: str) -> "tuple[Any, float]":
        t = self._mono()
        try:
            status, body = self.client.get(path)
        except RefusedRequest:
            raise
        except (PollError, LoginDisabledError):
            raise
        except urllib.error.URLError as exc:
            raise PollError(path, f"{type(exc).__name__}: {getattr(exc, 'reason', exc)}") from None
        except Exception as exc:  # noqa: BLE001  (timeout, reset, ...)
            raise PollError(path, f"{type(exc).__name__}: {exc}") from None
        lat = self._mono() - t
        text = body.decode("utf-8", errors="replace")
        if status != 200:
            raise PollError(path, f"HTTP {status}: {text[:300]}")
        try:
            return strip_secrets(json.loads(text)), lat
        except ValueError:
            raise PollError(path, f"malformed JSON body: {text[:300]!r}") from None

    def poll_once(self) -> bool:
        """One cycle. Returns True when every request succeeded. Never raises."""
        self.cycle += 1
        rec: dict[str, Any] = {"t": self._wall(), "cycle": self.cycle}
        paths = dict(POLL_PATHS)
        if (self.cycle - 1) % self.slow_every == 0:
            paths.update(SLOW_PATHS)
        lat_total = 0.0
        lats: dict[str, float] = {}
        err: Optional[Any] = None
        denied_errs: "dict[str, str]" = {}
        try:
            for key, path in paths.items():
                if self._denied_until.get(path, 0) > self.cycle:
                    continue
                try:
                    body, lat = self._fetch_json(key, path)
                except LoginDisabledError as exc:
                    # Keep polling the other paths; retry this one only every Nth cycle.
                    denied_errs[path] = exc.msg
                    self._denied_until[path] = self.cycle + DENIED_RETRY_CYCLES
                    continue
                except PollError as exc:
                    err = exc
                    break
                self._denied_until.pop(path, None)
                rec[key] = body
                lats[key] = round(lat, 3)
                lat_total += lat
            if self.client.relogins != self._last_relogins:
                self._last_relogins = self.client.relogins
                self.event("session re-login")
        except Exception as exc:  # noqa: BLE001  (the loop must never die)
            err = PollError("poll", f"{type(exc).__name__}: {exc}")
        if self.t0 is None:
            self.t0 = rec["t"]
        if err is None and denied_errs and not lats:
            # Nothing answered at all: treat as a failed cycle (backoff).
            err = LoginDisabledError(next(iter(denied_errs)))
        if err is not None or denied_errs:
            self.error_count += 1
            rec["errors"] = dict(denied_errs)
            if err is not None:
                rec["errors"][err.endpoint] = err.msg
        rec["lat"] = lats
        if (self.cycle - 1) % self.slow_every == 0 and err is None:
            try:  # the CT map can be re-derived mid-run (a sweep, a commissioning edit): re-read it with the slow paths; a failure here is not a poll error
                body, _ = self._fetch_json("zones", SNAPSHOT_PATHS["zones"])
                self._set_ct_mask(body, "poll")
            except Exception:  # noqa: BLE001
                pass
        if self.ct_mask:
            rec["ct_mask"] = self.ct_mask
        if "exec" in rec or "status" in rec:
            self._write_poll(rec)
            try:
                self._csv.writerow(build_csv_row(rec, rec["t"] - self.t0, lat_total, 1 if err else 0))
                self._csv_fh.flush()
                for line in self.tracker.update(rec):
                    self.event(line)
            except Exception as exc:  # noqa: BLE001
                self.event(f"internal error while recording: {type(exc).__name__}: {exc}")
        else:
            self._write_poll({"t": rec["t"], "cycle": self.cycle, "kind": "error", "errors": rec.get("errors", {}),
                              "lat": lats})
        for line in self.client.pending_events:
            self.event(line)
        self.client.pending_events.clear()
        if err is not None:
            self.event(f"poll error: {err.endpoint}: {err.msg}"[:400])
        self._echo(self.status_line(rec, err))
        return err is None

    def status_line(self, rec: dict, err: Optional[PollError]) -> str:
        row = build_csv_row(rec, rec["t"] - (self.t0 or rec["t"]), 0.0, 0)
        temps = "/".join("-" if row[f"z{i}_temp_c"] is None else f"{row[f'z{i}_temp_c']:.0f}" for i in range(ZONES))
        duty = "/".join("-" if row[f"z{i}_duty"] is None else f"{row[f'z{i}_duty']:.2f}" for i in range(ZONES))
        raw = "/".join("-" if row[f"ch{i}_temp_c"] is None else f"{row[f'ch{i}_temp_c']:.0f}" for i in range(ZONES))
        stc = "-" if row["safety_tc_c"] is None else f"{row['safety_tc_c']:.0f}"
        s = (f"{row['time_iso'][11:19]} cyc {self.cycle} run={row['run_state'] or '-'} T={temps} "
             f"raw={raw} safety={stc} duty={duty} "
             f"at={row['at_phase'] or '-'} errs={self.error_count} session={self.client.session_state()}")
        if err:
            s += f" LAST ERROR {err.endpoint}: {err.msg[:60]}"
        return s

    # -- snapshots
    def snapshot(self, name: str, end: bool = False) -> None:
        paths = dict(SNAPSHOT_PATHS)
        if end:
            paths.update(END_ONLY_PATHS)
        snap: dict[str, Any] = {"t": self._wall(), "kind": name, "bodies": {}, "errors": {}}
        for key, path in paths.items():
            try:
                body, _ = self._fetch_json(key, path)
                snap["bodies"][key] = body
            except Exception as exc:  # noqa: BLE001
                snap["errors"][key] = str(exc)[:300]
            self._sleep(min(0.2, self.period_s))
        if end:
            try:
                status, raw = self.client.get(TRACE_PATHS["autotune_trace_csv"])
                if status == 200 and len(raw) <= MAX_TRACE_BYTES:
                    with open(self.paths["autotune_trace_end.csv"], "wb") as fh:
                        fh.write(raw)
                else:
                    snap["errors"]["autotune_trace_csv"] = f"HTTP {status}, {len(raw)} bytes, not saved"
            except Exception as exc:  # noqa: BLE001
                snap["errors"]["autotune_trace_csv"] = str(exc)[:300]
        self._set_ct_mask(snap["bodies"].get("zones"), name)
        target = self.paths["snapshot_end.json" if end else "snapshot_start.json"]
        if os.path.exists(target):
            # never overwrite captured data: restart keeps the first snapshot, later ones get a suffix
            base, ext = os.path.splitext(target)
            n = 2
            while os.path.exists(f"{base}_{n}{ext}"):
                n += 1
            target = f"{base}_{n}{ext}"
        with open(target, "w", encoding="utf-8") as fh:
            json.dump(strip_secrets(snap), fh, indent=1)
        self.event(f"{name} written ({len(snap['bodies'])} ok, {len(snap['errors'])} failed)")

    def next_delay(self) -> float:
        """Seconds to wait before the next cycle: the period, or the backoff step after failures."""
        if not self.fail_streak:
            return self.period_s
        return max(self.period_s, self.backoff_steps[min(self.fail_streak, len(self.backoff_steps)) - 1])

    # -- main loop
    def run(self, max_hours: float = 24.0, once: bool = False, stop: Optional[Callable[[], bool]] = None) -> None:
        deadline = self._mono() + max_hours * 3600.0
        self.event("logger started")
        try:
            try:
                self.snapshot("snapshot_start")
            except Exception as exc:  # noqa: BLE001
                self.event(f"start snapshot failed: {exc}")
            while True:
                ok = self.poll_once()
                self.fail_streak = 0 if ok else self.fail_streak + 1
                if self.tracker.ended and not self._end_written and ok:
                    self._end_written = True
                    self.event("run returned to idle: writing end snapshot")
                    self.snapshot("snapshot_end", end=True)
                if once or (stop and stop()) or self._mono() >= deadline:
                    break
                delay = self.next_delay()
                waited = 0.0
                while waited < delay and not (stop and stop()):
                    step = min(0.5, delay - waited)
                    self._sleep(step)
                    waited += step
        except KeyboardInterrupt:
            self.event("interrupted (Ctrl+C)")
        finally:
            if not self._end_written and self.cycle > 0:
                try:
                    self.snapshot("snapshot_end", end=True)
                except BaseException as exc:  # noqa: BLE001
                    self.event(f"end snapshot failed: {exc}")
            self.event("logger stopped")
            self.close()


# ---------------------------------------------------------------- status mode
def _session_from_events(folder: str) -> str:
    evp = os.path.join(folder, "events.log")
    if not os.path.isfile(evp):
        return "anonymous"
    with open(evp, "r", encoding="utf-8", errors="replace") as fh:
        text = fh.read()
    if "login disabled for this run" in text:
        return "login-disabled"
    return "logged-in" if "session re-login" in text else "anonymous"


def status_from_folder(folder: str) -> str:
    """Latest state of an existing run folder. Never contacts the kiln."""
    poll = os.path.join(folder, "poll.jsonl")
    if not os.path.isfile(poll):
        return f"no poll.jsonl in {folder}"
    last_ok = None
    lines = errors = 0
    with open(poll, "r", encoding="utf-8", errors="replace") as fh:
        for raw in fh:
            raw = raw.strip()
            if not raw:
                continue
            try:
                obj = json.loads(raw)
            except ValueError:
                continue
            lines += 1
            if obj.get("kind") == "error" or "errors" in obj:
                errors += 1
            if "exec" in obj or "status" in obj:
                last_ok = obj
    if last_ok is None:
        return f"{folder}: {lines} lines, no successful cycle yet, {errors} errors"
    row = build_csv_row(last_ok, 0.0, 0.0, 0)
    age = time.time() - last_ok["t"]
    ev = ""
    evp = os.path.join(folder, "events.log")
    if os.path.isfile(evp):
        with open(evp, "r", encoding="utf-8", errors="replace") as fh:
            tail = fh.read().splitlines()[-3:]
        ev = "\nlast events:\n  " + "\n  ".join(tail) if tail else ""
    parts = [f"last good sample {row['time_iso']} ({age:.0f} s ago), {lines} lines, {errors} with errors",
             f"run={row['run_state']} segment={row['segment']}/{row['segment_count']} target={row['target_c']}"]
    for i in range(ZONES):
        parts.append(f"zone {i}: temp={row[f'z{i}_temp_c']} set={row[f'z{i}_setpoint_c']} "
                     f"duty={row[f'z{i}_duty']} amps={row[f'z{i}_zone_amps']}")
    parts.append(f"session: {_session_from_events(folder)}")
    parts.append(f"safety tc={row['safety_tc_c']} trip={row['trip_reason_words']} uptime={row['uptime_s']}")
    parts.append(f"autotune state={row['at_state']} phase={row['at_phase']} flags={row['at_flag_names']} "
                 f"t_test stated={row['t_test_stated_c']} taken={row['t_test_taken_c']} "
                 f"remaining={row['est_remaining_s']}")
    return "\n".join(parts) + ev


# ---------------------------------------------------------------- CLI
def default_out_dir(base: str = "logs") -> str:
    return os.path.join(base, "kilnrun_" + datetime.datetime.now().strftime("%Y%m%d_%H%M%S"))


def main(argv: Optional["list[str]"] = None) -> int:
    ap = argparse.ArgumentParser(prog="kiln_run_logger", description="Read-only kiln run logger.")
    ap.add_argument("--host", default=os.environ.get("KILNCTL_KILN_HOST"), help="kiln address (or env KILNCTL_KILN_HOST)")
    ap.add_argument("--period", type=float, default=10.0, help=f"seconds per cycle (min {MIN_PERIOD_S:g})")
    ap.add_argument("--out", default=None, help="run folder (default logs/kilnrun_<stamp>); appended to if it exists")
    ap.add_argument("--max-hours", type=float, default=24.0)
    ap.add_argument("--once", action="store_true", help="single cycle (dry run)")
    ap.add_argument("--status", metavar="FOLDER", help="print the latest state of a run folder and exit; no network")
    args = ap.parse_args(argv)
    if args.status:
        print(status_from_folder(args.status))
        return 0
    if not args.host:
        ap.error("--host is required (or set KILNCTL_KILN_HOST)")
    if args.period < MIN_PERIOD_S:
        ap.error(f"--period must be at least {MIN_PERIOD_S:g} s")
    out = args.out or default_out_dir()
    client = KilnReadClient(args.host)
    stop_flag = {"stop": False}

    def _sig(_s, _f):  # noqa: ANN001
        stop_flag["stop"] = True

    for sig in (signal.SIGINT, signal.SIGTERM):
        try:
            signal.signal(sig, _sig)
        except Exception:  # noqa: BLE001
            pass
    lg = RunLogger(client, out, period_s=args.period,
                   echo=lambda s: print("\r" + s[:200].ljust(100), end="", flush=True))
    print(f"run folder: {out}", flush=True)
    lg.run(max_hours=args.max_hours, once=args.once, stop=lambda: stop_flag["stop"])
    print("\nstopped", flush=True)
    return 0


if __name__ == "__main__":
    sys.exit(main())
