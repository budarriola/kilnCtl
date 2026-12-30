"""Scenario clock and example-state for the UI preview. Memory only: nothing is read from or sent to a kiln.

Everything here is invented example data. A POST changes the in-memory state and is gone after a restart.
"""
import glob
import json
import math
import os
import threading
import time

HERE = os.path.dirname(os.path.abspath(__file__))
SCEN_DIR = os.path.join(HERE, "scenarios")
DEFAULT_SCENARIO = "heating"


def list_scenarios():
    out = []
    for p in sorted(glob.glob(os.path.join(SCEN_DIR, "*.json"))):
        with open(p, encoding="utf-8") as f:
            d = json.load(f)
        out.append({"name": d["name"], "title": d.get("title", d["name"]), "file": p})
    return out


# The example firing profile (cone 6 glaze, four segments), shared by the web part, the history log and the generator of the scenario files.
PLAN = [(0, 24.0), (10800, 600.0), (21600, 900.0), (30600, 1222.0), (32400, 1222.0)]
PLAN_TOTAL_S = 32400
KILN_KW = 11.0
CONE_TABLE = [("022", 586.0), ("018", 717.0), ("06", 999.0), ("04", 1063.0), ("02", 1120.0), ("1", 1137.0), ("3", 1168.0),
              ("5", 1186.0), ("6", 1222.0), ("7", 1240.0)]


def plan_c(t):
    if t <= 0:
        return PLAN[0][1]
    for (t0, c0), (t1, c1) in zip(PLAN, PLAN[1:]):
        if t <= t1:
            return c0 + (c1 - c0) * (t - t0) / float(t1 - t0)
    return PLAN[-1][1]


def plan_seg(t):
    """(1-based segment, segment count, dwelling, slope in C per minute) at plan time t."""
    for k, ((t0, c0), (t1, c1)) in enumerate(zip(PLAN, PLAN[1:])):
        if t <= t1:
            return k + 1, len(PLAN) - 1, c1 == c0, (c1 - c0) / (t1 - t0) * 60.0
    return len(PLAN) - 1, len(PLAN) - 1, True, 0.0


def duty_base(t):
    return 0.35 if plan_seg(t)[2] else 0.75


def energy_wh(upto_s):
    """Energy of a firing that ran upto_s seconds: heater power times the typical duty of each 5 min."""
    wh = 0.0
    for k in range(int(min(upto_s, PLAN_TOTAL_S) // 300)):
        wh += KILN_KW * 1000.0 * duty_base(k * 300 + 150) * 300 / 3600.0
    return wh


def cone_for(eq_c):
    """(cone reached or None, next cone or None, percent of the way to the next)."""
    reached, nxt = None, None
    for lab, c in CONE_TABLE:
        if c <= eq_c:
            reached = (lab, c)
        elif nxt is None:
            nxt = (lab, c)
    pct = None
    if nxt is not None:
        lo = reached[1] if reached else 500.0
        pct = max(0.0, min(99.9, (eq_c - lo) / (nxt[1] - lo) * 100.0))
    return (reached[0] if reached else None), (nxt[0] if nxt else None), pct


class Preview:
    """The one shared state. All access under self.lock."""

    def __init__(self):
        self.lock = threading.RLock()
        self.unit = "F"
        self.logged_in = True
        self.speed = 1.0          # 0 = paused
        self.store = {}           # edits made through POSTs, cleared by load()
        self.scen = None
        self.load(DEFAULT_SCENARIO)

    # ---- scenario and clock -------------------------------------------------
    def load(self, name):
        path = os.path.join(SCEN_DIR, os.path.basename(name) + ".json")
        with open(path, encoding="utf-8") as f:
            self.scen = json.load(f)
        self.store = {}
        self.t_base = 0.0
        self.t_mark = time.monotonic()
        self.run_override = None   # state name set by the start/pause/stop buttons
        self.run_t0 = 0.0
        self.boot = time.monotonic()
        return self.scen

    def t(self):
        with self.lock:
            return self.t_base + (time.monotonic() - self.t_mark) * self.speed

    def set_speed(self, speed):
        with self.lock:
            self.t_base = self.t()
            self.t_mark = time.monotonic()
            self.speed = float(speed)

    # ---- derived values -----------------------------------------------------
    def state_name(self):
        return self.run_override or self.scen["run"]["state"]

    def zone_count(self):
        return int(self.scen["zones"])

    def zone_temp(self, i):
        """Temperature in C of zone i now, or None when its thermocouple is lost."""
        if self.scen["thermocouple_lost"][i]:
            return None
        c = self.scen["temps"][min(i, len(self.scen["temps"]) - 1)]
        t = self.t()
        st = self.state_name()
        rate = c["rate_c_per_min"]
        if self.run_override in ("idle", "stopped"):
            rate = -0.8 if self.scen["run"]["state"] not in ("idle",) else 0.0
        v = c["start_c"] + rate * t / 60.0
        v = max(c["min_c"], min(c["max_c"], v))
        return round(v + c["wobble_c"] * math.sin(t / 37.0 + i), 2)

    def duty(self, i):
        st = self.state_name()
        if st in ("idle", "paused", "cooling", "finished", "finished_short", "fault", "stopped", "done"):
            return 0.0
        base = float(self.scen["temps"][min(i, len(self.scen["temps"]) - 1)]["duty"])
        if base >= 0.99:
            return 1.0
        return max(0.05, min(0.98, base + 0.10 * math.sin(self.t() / 53.0 + i * 2.0)))

    def amps(self, i):
        d = self.duty(i)
        c = self.scen["temps"][min(i, len(self.scen["temps"]) - 1)]
        return round(c["current_a"] if d > 0 else 0.0, 1)

    def elapsed_s(self):
        r = self.scen["run"]
        st = self.state_name()
        if st in ("heating", "holding", "held_back", "autotune", "running"):
            return int(r["elapsed_s"] + (self.t() - self.run_t0))
        return int(r["elapsed_s"])

    def remaining_s(self):
        r = self.scen["run"]
        st = self.state_name()
        if st in ("heating", "holding", "held_back", "autotune", "running"):
            return max(0, int(r["remaining_s"] - (self.t() - self.run_t0)))
        return int(r["remaining_s"])

    def max_temp(self):
        ts = [self.zone_temp(i) for i in range(self.zone_count())]
        ts = [x for x in ts if x is not None]
        return max(ts) if ts else None

    def peak_c(self, i):
        """Highest temperature zone i reached in the shown firing (the history's maximum)."""
        r = self.scen["run"]
        cur = self.zone_temp(i)
        cur = 24.0 if cur is None else cur
        if r.get("peak_c") is not None:
            return float(r["peak_c"]) - 3.0 * i
        return max(cur, 24.0)

    def hist_temp(self, i, t):
        """Logged temperature of zone i at firing time t, ending at the zone's current value at elapsed time."""
        r = self.scen["run"]
        e = max(1, self.elapsed_s())
        cur = self.zone_temp(i)
        cur = 24.0 if cur is None else cur
        pk = self.peak_c(i)
        noise = 2.5 * math.sin(t / 700.0 + i * 2.1)
        if t <= PLAN_TOTAL_S and not (e > PLAN_TOTAL_S and False):
            if e <= PLAN_TOTAL_S:   # still following the plan: scale it so the end meets the current value
                pe = plan_c(e)
                k = (cur - 24.0) / (pe - 24.0) if pe > 24.0 else 1.0
                lag = -3.0 * (i + 1) * min(1.0, t / 3600.0)
                return 24.0 + (plan_c(t) - 24.0) * k + (noise * (1 - (t / float(e)) ** 3) if e > 0 else 0) + lag * 0.0
            k = (pk - 24.0) / (PLAN_TOTAL_S and (plan_c(PLAN_TOTAL_S) - 24.0))
            return 24.0 + (plan_c(t) - 24.0) * k + noise
        s = (t - PLAN_TOTAL_S) / float(max(1, e - PLAN_TOTAL_S))
        return cur + (pk - cur) * max(0.0, 1.0 - s) ** 1.5

    def uptime_s(self):
        return int(time.monotonic() - self.boot) + 3 * 3600 + 17 * 60

    # ---- run buttons --------------------------------------------------------
    def start_run(self, profile_name=None):
        with self.lock:
            r = self.scen["run"]
            self.run_override = "heating"
            self.run_t0 = self.t()
            if r["state"] in ("idle", "finished", "finished_short", "fault", "cooling"):
                self.scen["run"] = dict(r, state="heating", profile=profile_name or "Cone 6 glaze", segment=1,
                                        segments=5, setpoint_c=900, final_c=1222, elapsed_s=0, remaining_s=30000)
                self.scen["temps"] = [dict(c, start_c=self.zone_temp_or(i, 24), rate_c_per_min=3.5, duty=0.8, current_a=36.0, wobble_c=0.6)
                                      for i, c in enumerate(self.scen["temps"])]
                self.scen["trip"] = None
                self.t_base = 0.0
                self.t_mark = time.monotonic()
                self.run_t0 = 0.0
            else:
                self.run_t0 = self.t()
            self.scen["run"]["state"] = "heating"
            self.run_override = None

    def zone_temp_or(self, i, d):
        v = self.zone_temp(i)
        return d if v is None else v

    def pause_run(self):
        with self.lock:
            self._freeze_run("paused")

    def resume_run(self):
        with self.lock:
            self._freeze_run("heating")

    def stop_run(self):
        with self.lock:
            self._freeze_run("cooling")
            self.scen["cooling"] = {"rate_c_per_min": -1.2, "safe_open_c": 100}

    def _freeze_run(self, state):
        """Fold the elapsed clock into the scenario so a state switch keeps temperatures and times continuous."""
        r = self.scen["run"]
        el, rem = self.elapsed_s(), self.remaining_s()
        temps = []
        for i, c in enumerate(self.scen["temps"]):
            now = self.zone_temp(i)
            now = c["start_c"] if now is None else now
            rate = c["rate_c_per_min"]
            if state == "paused":
                rate = -0.3
            elif state == "cooling":
                rate = -1.2
            elif state == "heating":
                rate = 3.5 if rate <= 0 else rate
            temps.append(dict(c, start_c=now, rate_c_per_min=rate, wobble_c=c["wobble_c"], duty=0.8 if state == "heating" else 0.0,
                              current_a=36.0 if state == "heating" else 0.0))
        self.scen["temps"] = temps
        self.scen["run"] = dict(r, state=state, elapsed_s=el, remaining_s=rem if state != "cooling" else 0)
        self.t_base = 0.0
        self.t_mark = time.monotonic()
        self.run_t0 = 0.0
        self.run_override = None


PREVIEW = Preview()
