"""Example answers for the kiln's HTTP API: same paths and field names as the C handlers in
firmware/KilnFW/App/drivers/http. Everything is invented; nothing is read from or sent to a kiln.

Each handler is called as handler(req) with req.path, req.query (dict), req.body (dict from JSON or form) and
returns (status, content_type, bytes) or a JSON-able object (status 200).
"""
import json
import math
import time

import preview_state as ps
from preview_state import PREVIEW as P

# ---------------------------------------------------------------------------------------------------------------
# helpers


def c_to_f(c):
    return c * 9.0 / 5.0 + 32.0


def zone_names():
    return list(P.scen["zone_names"])[:P.zone_count()]


def _store(key, default):
    """Edits made by POSTs live in P.store; the first read creates them from the default."""
    if key not in P.store:
        P.store[key] = default() if callable(default) else default
    return P.store[key]


def _merge(dst, src):
    """Put the posted fields into the stored dict, converting numbers and booleans the way a form would send them."""
    for k, v in src.items():
        if isinstance(v, str):
            s = v.strip()
            if s.lower() in ("true", "false"):
                v = s.lower() == "true"
            else:
                try:
                    v = int(s)
                except ValueError:
                    try:
                        v = float(s)
                    except ValueError:
                        v = s
        dst[k] = v
    return dst


def ok(**kw):
    d = {"ok": True}
    d.update(kw)
    return d


def err(msg, status=400):
    return (status, "application/json", json.dumps({"ok": False, "error": msg}).encode())


# ---------------------------------------------------------------------------------------------------------------
# auth

def session(req):
    with P.lock:
        return {"role": "admin" if P.logged_in else "none", "prompt": False, "seconds_left": 1800 if P.logged_in else 0,
                "bootstrap_needed": False, "auth_enabled": True}


def login(req):
    # The preview never reads the posted credentials: any input is accepted and discarded.
    with P.lock:
        P.logged_in = True
    return ok()


def logout(req):
    with P.lock:
        P.logged_in = False
    return ok()


def session_extend(req):
    return ok()


def auth_config(req):
    return _store("auth_config", lambda: {"web_enabled": True, "lcd_enabled": False, "web_timeout_min": 30, "lcd_timeout_min": 5,
                                          "admin_username": "admin", "admin_password_set": True, "user_password_set": False,
                                          "user_pin_set": False, "admin_pin_set": False})


def auth_totp_status(req):
    return {"enabled": False, "enrolled": False, "pending": False, "board_time_utc": int(time.time()), "sntp_synced": True}


# ---------------------------------------------------------------------------------------------------------------
# dashboard

def _channel(i):
    v = P.zone_temp(i) if i < P.zone_count() else None
    d = {"channel": i, "temp_c": v if v is not None else 0.0, "cj_c": 31.5 + i * 0.2,
         "valid": v is not None, "fault_status": 0 if v is not None else 1, "spi_failed": False, "stale": False,
         "age_ms": 120}
    if i >= P.zone_count():
        d["unassigned"] = True
        d["valid"] = False
    return d


TRIP_WORDS = {"S1": (1, "Over temperature", "The safety thermocouple read above the absolute limit.",
                     "Let the kiln cool, check the thermocouple and the settings, then clear the trip.")}


def status(req):
    n = P.zone_count()
    link_down = P.scen["safety_link"] == "down"
    trip = P.scen.get("trip")
    st = P.state_name()
    heating = P.duty(0) > 0
    mt = P.max_temp()
    amps = [P.amps(i) for i in range(n)] + [0.0] * (3 - n)
    d = {"ok": True, "io_ready": True,
         "relays": [{"relay": r, "on": (r <= n and P.duty(r - 1) > 0.5)} for r in range(1, 9)],
         "relay_cycles": [1200 + 40 * r for r in range(8)],
         "relay_life": [{"relay": r, "type": "ssr", "cycles": 1200 + 40 * r, "uses": 600 + 20 * r, "rated": None, "percent": None, "tier": "ok"} for r in range(1, 4)],
         "relay_life_tier": "ok",
         "thermo_ready": True, "thermo_spi_wedged": False, "flush_last_us": 410, "flush_max_us": 980, "flush_count": 5120,
         "channels": [_channel(i) for i in range(3)],
         "safety_ready": not link_down, "zones_config_valid": P.scen["setup_complete"],
         "zones_config_load_fault": False, "zones_config_migration_persist_fault": False,
         "kiln_cfg_swap_boot_fault": False, "safety_tc_reconfig_gave_up": False, "safety_s1_abs_max_disabled": False,
         "safety_s8_rate_guard_disabled": False, "config_volatile_dirty": False,
         "safety_temp_c": None if link_down or mt is None else round(mt + 2.0, 1),
         "safety_tc_is_separate_sensor": True, "enclosure_temp_c": 33.4,
         "power_w": round(sum(amps[i] * 240 * P.duty(i) for i in range(n))) if heating else 0,
         "ct_current_a": amps, "ct_counts": [int(a * 41) for a in amps], "ct_topology": "per_zone", "ct_fitted": [True] * n + [False] * (3 - n),
         "ct_summed_attrib_zone": None,
         "safety_relay_energized": None if link_down else heating, "safety_heating_enabled": None if link_down else (trip is None),
         "safety_tripped": bool(trip), "heat_block_sources": 0, "zone_blocked_mask": 0,
         "self_protocol_version": 17, "link_version_known": not link_down,
         "link_version_compatible": None if link_down else True, "peer_protocol_version": None if link_down else 17,
         "drdy_provider": False, "j7_ride_ready": True, "ct_leak": False,
         "diag_ever_received": not link_down, "trip_event_ever_received": bool(trip),
         "recovery_mode": False, "factory_reset_in_flight": False,
         "safety_build_known": not link_down, "safety_config_version": None if link_down else 4,
         "safety_config_crc": None if link_down else 43690,
         "safety_build_dirty": None if link_down else False, "safety_build_commit": None if link_down else "preview0",
         "safety_build_datetime": None if link_down else "Jan  1 2026 12:00:00",
         "nvs_sections": [{"name": "zones", "present": True, "mounted": True}, {"name": "profiles", "present": True, "mounted": True}],
         "fw_version_known": True, "fw_version": "1.2.3-preview", "fw_build": "preview",
         "uptime_s": P.uptime_s(), "reset_reason": "power_on",
         "heap_internal": {"free": 120000, "largest_free_block": 80000, "min_free": 90000, "total": 300000},
         "heap_internal_largest_low": None,
         "heap_spiram": {"free": 6000000, "largest_free_block": 5000000, "min_free": 5500000, "total": 8000000},
         "heap_dma": {"free": 60000, "largest_free_block": 40000, "min_free": 50000, "total": 100000},
         "persist_scratch_fallbacks": 0, "pico_reboot_seq": 0, "pico_reboot_latched": False, "pico_reboot_lost_trip_only": False,
         "flash_size": 16777216, "flash_partition_size": 3407872, "flash_used": 2100000,
         "temp_unit": P.unit, "ramp_assist_enabled": False,
         "estop_pressed": False if not link_down else None, "estop_seen": True,  # example: the board has seen the emergency stop pressed and released
         "time_synced": True, "time_now_epoch": int(time.time()), "time_last_sync_epoch": int(time.time()) - 600, "time_tz": "UTC0",
         "watchdog_panic_disabled": False, "touch_calibrated": True, "touch_cal_supported": "yes"}
    cool = P.scen.get("cooling")
    hot = mt if mt is not None else 24.0
    if cool and st in ("cooling", "finished", "finished_short", "stopped"):
        safe = float(cool["safe_open_c"])
        rate_h = abs(cool["rate_c_per_min"]) * 60.0
        d["cooling"] = {"state": 3 if hot <= safe else 2, "sensor": 0, "rate_c_h": round(rate_h, 1),
                        "eta_s": 0 if hot <= safe else int((hot - safe) / rate_h * 3600), "hot_c": round(hot, 1), "safe_c": safe, "src": 1,
                        "tbl_s": [21600, 18000, 14400, 10800, 7200]}
    else:
        d["cooling"] = {"state": 0, "sensor": 0, "rate_c_h": None, "eta_s": None, "hot_c": round(hot, 1), "safe_c": 100.0, "src": 1,
                        "tbl_s": [21600, 18000, 14400, 10800, 7200]}
    if not link_down:
        d.update({"diag_boot_reason": 0, "diag_context_frames_ok": 5000, "diag_context_frames_bad": 0,
                  "diag_tx_frames_dropped": 0, "diag_log_frames_dropped": 0,
                  "diag_trip_reason": trip and TRIP_WORDS.get(trip["reason"], (1,))[0] or 0,
                  "diag_trip_reason_words": trip["text"] if trip else "none", "diag_trip_reason_cause": "", "diag_trip_reason_remedy": "",
                  "diag_warn_mask": 0, "diag_trip_mask": 1 if trip else 0, "diag_state": 3 if trip else 1, "trip_is_test": False,
                  "diag_age_ms": 250, "diag_context_age_100ms": 3})
    if trip:
        w = TRIP_WORDS.get(trip["reason"], (1, trip["text"], "", ""))
        d.update({"trip_reason": w[0], "trip_reason_words": trip["text"], "trip_reason_cause": w[2], "trip_reason_remedy": w[3],
                  "trip_event_age_ms": 600000, "trip_safety_tc_c": 1262.0, "trip_deciding_threshold": 1260.0,
                  "trip_fault_sources": 0, "trip_fault_sources_valid": True,
                  "trip_fault_sources_words": "not captured"})
    return d


def _exec_state_name():
    st = P.state_name()
    return {"idle": "idle", "heating": "running", "holding": "running", "held_back": "running", "autotune": "running",
            "paused": "paused", "cooling": "done", "finished": "done", "finished_short": "done", "fault": "faulted"}.get(st, "idle")


def _plan_points():
    return [[t, c] for t, c in ps.PLAN]


def _heatwork(i, sname):
    """Heat work shown on a zone's card: nothing before the kiln is hot enough, then the cone reached and the share of the target cone."""
    pk = P.peak_c(i)
    if sname == "idle" or P.scen["run"]["profile"] in (None, "Autotune") or pk < 580.0:
        return None
    eq = pk if sname in ("done", "faulted") else pk - 8.0
    cone, nxt, npct = ps.cone_for(eq)
    pct = 100.0 if eq >= 1222.0 else round(100.0 * max(0.0, (eq - 500.0) / 722.0) ** 3, 1)
    d = {"active": sname == "running", "cone": cone, "target_cone": "6", "pct": pct, "eq_c": round(eq, 1), "next_cone": nxt,
         "next_pct": round(npct, 1) if npct is not None else None}
    if cone == "6":
        d["next_cone"], d["next_pct"] = ("7", round(max(0.0, (eq - 1222.0) / 18.0 * 100.0), 1)) if eq < 1240 else (None, None)
    return d


def profile_exec(req):
    r = P.scen["run"]
    sname = _exec_state_name()
    active = sname in ("running", "paused")
    n = P.zone_count()
    el, rem = P.elapsed_s(), P.remaining_s()
    st = P.state_name()
    planrun = r["profile"] not in (None, "Autotune")
    seg_i, seg_n, dwelling, tgt = max(0, r["segment"] - 1), r["segments"], st == "holding", float(r["setpoint_c"])
    dwell_rem = 0
    if planrun and active:
        seg, seg_n, dwelling, _ = ps.plan_seg(el)
        seg_i = seg - 1
        tgt = 1222.0 if dwelling else round(ps.plan_c(el) + 4.0, 2)
        dwell_rem = max(0, ps.PLAN_TOTAL_S - el) if dwelling else 0
    elif planrun and sname in ("done", "faulted"):
        seg_i, seg_n, dwelling, tgt = 3, 4, True, 1222.0
    zones = []
    for i in range(n):
        v = P.zone_temp(i)
        d = {"zone": i, "actual_c": v if v is not None else 0.0, "actual_valid": v is not None,
             "tc_lag_corr_cc": 0, "cool_slow": False, "relay_on": P.duty(i) > 0.5, "duty": P.duty(i), "control_mode": 1,
             "faulted": False, "fault_reason": "", "fault_guard": 0, "heat_blocked": False, "heat_blocked_sources": 0,
             "relay_starved_s": 0.0, "relay_denied_reason": 0, "ff_hold_used_matrix": False, "ff_hold_infeasible": False,
             "ff_membership_change_count": 0, "ramp_lag_sustained": r["held_back_zone"] == i, "ramp_lag_held_s": 0.0,
             "ramp_lag_commanded_rate_c_per_hr": 150.0, "ramp_lag_achieved_rate_c_per_hr": 110.0 if r["held_back_zone"] == i else 150.0,
             "firing_stats": {"mean_error_c": 1.2, "max_overshoot_c": 3.1, "max_overshoot_elapsed_s": 5000, "max_overshoot_segment": 2,
                              "max_undershoot_c": -4.0, "max_undershoot_elapsed_s": 3000, "max_undershoot_segment": 1,
                              "iae_raw_c_s": 1200.0, "iae_normalized": 0.012, "ramp_err_mean_c": 1.5, "ramp_err_max_c": 6.0,
                              "dwell_err_mean_c": 0.4, "dwell_err_max_c": 1.1, "sample_count": max(1, el // 10), "excluded_sample_count": 0,
                              "duration_s": el}}
        hw = _heatwork(i, sname)
        if hw:
            d["heatwork"] = hw
        zones.append(d)
    held = r["held_back_zone"]
    plan_ahead = None
    if active and planrun:
        now_c = round(P.max_temp() or 24.0, 1)
        plan_ahead = [[0, now_c]] + [[t - el, c] for t, c in ps.PLAN if t > el]
    d = {"state": sname, "profile_id": 0, "profile_name": r["profile"] or "", "zone_mask": (1 << n) - 1,
         "segment_index": seg_i, "segment_count": seg_n, "dwelling": dwelling, "target_c": tgt if (active or sname in ("done", "faulted")) else 0.0,
         "segment_elapsed_s": (el - int([0, 10800, 21600, 30600][min(seg_i, 3)])) if planrun else el, "dwell_remaining_s": dwell_rem,
         "ramp_lock_held": held is not None, "ramp_lock_lagging_mask": (1 << held) if held is not None else 0,
         "ramp_stretch_segment_s": 300.0 if held is not None else 0.0, "ramp_stretch_total_s": 300.0 if held is not None else 0.0,
         "fault_reason": (P.scen.get("trip") or {}).get("text", "") if sname == "faulted" else "",
         "pause_reason": "Paused by you" if sname == "paused" else "",
         "fault_guard": 1 if sname == "faulted" else 0, "mode_state_fault_latched": False, "mode_state_violation_count": 0,
         "zone_blocked_mask": 0, "autotune_active": st == "autotune", "at_hold_max_left_s": 0, "at_relay_need_s": 0,
         "total_planned_s": (ps.PLAN_TOTAL_S if planrun else el + rem) if (active or sname == "done") else None, "elapsed_s": el,
         "remaining_s": (max(0, ps.PLAN_TOTAL_S - el) if planrun else rem) if active else None, "remaining_is_estimate": False,
         "plan_ahead": plan_ahead, "runs": [], "at_test_c": None, "limit_h": settings_display(req)["firing_limit_h"], "weak_release": False, "weak_release_mask": 0,
         "last_run": {"present": False},
         "ct_drift": 0, "ct_drift_a": [0.0] * 3, "zones": zones, "aux": []}
    wm = int((P.scen.get("run") or {}).get("weld_mask") or 0) & 7   # WELD-REPORT: zone bits of a heater relay found stuck on, as the kiln sends them (only when non-zero)
    if wm:
        d["weld"] = wm
    wn = (P.scen.get("run") or {}).get("warm")   # WARMNOTE: a firing that joined its program part way (only for a running or paused firing); "relay" with "left_min" > 0 is a relay step still running there
    if wn and active:
        d["warm"] = {"c": wn.get("start_c", 0.0), "e": int(wn.get("entry", 1)) - 1,
                     "r": [[int(wn["relay"]), int(wn["left_min"])]] if wn.get("relay") and int(wn.get("left_min") or 0) > 0 else []}
    if sname != "idle":
        d["witness"] = {"setup": False, "hot_start": False, "pre_done": False, "scheduled_dwell_min": 30, "added_min": 0, "headroom_min": 30,
                        "net_min": 0, "seq": 1, "cone_gen": 1, "placed_mask": 0, "observed_mask": 0, "anchored_mask": 0, "seg": None,
                        "pinned_zone": None, "cone_set": None, "look_due": None, "look_eta_min": None, "look_note": None, "hold_clock": 0,
                        "zones": [{"zone": z["zone"], "placed": False, "observed": False, "anchored": False, "duty_mean_300s": z["duty"],
                                   "own_setpoint_c": tgt, "trim_applied_c": 0.0} for z in zones]}
    if st == "autotune":
        d["profile_name"] = "Autotune"
    rr = int((P.scen.get("run") or {}).get("release_reason") or 0)
    rm = int((P.scen.get("run") or {}).get("release_mask") or 1)
    names = ["none", "equal_miss", "backstop", "cap", "drift_end", "j7_end", "plateau_end", "heatwork_end", "overfire_end", "slow_end", "tclost_end", "glaze_end", "limit_end", "limit_cool_end"]
    if st == "finished_short" and rr > 0:
        d["weak_release"] = {"reason": names[rr], "zone": 0, "e": 1140.0, "mask": rm}   # live: what the executor reports after the end
    elif st == "idle" and rr > 0 and (P.scen.get("run") or {}).get("after_reboot"):
        d["weak_release"] = {"boot_fs": {"reason": names[rr], "mask": rm}}   # after a restart: the stored record
    elif st == "finished_short":
        d["weak_release"] = True
        d["weak_release_mask"] = 4
        d["weak_release_reason"] = 1
    dv = (P.scen.get("run") or {}).get("deferred")   # G4SAG-R1: the firing is put off while a zone still creeps toward its peak ("creep") or the lead back-off was released ("backoff")
    if dv and st in ("heating", "held_back"):
        d["weak_release"] = {"zone": -1, "mask": 0, "reason": "none", "held_min": 0.0, "e": -1.0, "s": -1.0, "deferred": True, "deferred_wait": True, "deferred_about": True}
        if dv == "creep": d["weak_release"]["deferred_why"] = "creep"
        if dv == "dip":   # G4SAG-WAIT: the ending is put off while the kiln recovers from a dip
            d["weak_release"]["deferred_dip"] = True
            del d["weak_release"]["deferred_about"]
        d["remaining_is_estimate"] = True
    return d


def profile_plan(req):
    return {"profile_id": 0, "name": P.scen["run"]["profile"] or "Cone 6 glaze", "total_planned_s": ps.PLAN_TOTAL_S, "start_planned_s": ps.PLAN_TOTAL_S,
            "points": [{"t": t, "c": c} for t, c in ps.PLAN]}


def history_csv(req):
    hdr = "elapsed_s,desired_c" + "".join(",z%d_actual_c,z%d_duty,z%d_guard" % (i, i, i) for i in range(3)) + ",zone_mask" + \
          "".join(",z%d_lead_c" % i for i in range(3)) + ",phase\n"
    n = P.zone_count()
    el = P.elapsed_s()
    rows = []
    if P.state_name() == "idle" or P.scen["run"]["profile"] in (None, "Autotune"):
        el = 0
    for t in range(0, el + 1, 60):
        want = ps.plan_c(t)
        line = "%d,%.2f" % (t, want)
        for i in range(3):
            if i >= n:
                line += ",nan,nan,0"
                continue
            d = 0.0 if t > ps.PLAN_TOTAL_S else max(0.0, min(1.0, ps.duty_base(t) - 0.03 * i + 0.12 * math.sin(t / 530.0 + i * 2.0)))
            line += ",%.2f,%.3f,0" % (P.hist_temp(i, t), d)
        line += ",%d" % ((1 << n) - 1) + ",nan,nan,nan," + ("4" if t > ps.PLAN_TOTAL_S else "1") + "\n"
        rows.append(line)
    return (200, "text/csv", (hdr + "".join(rows)).encode())


def dashboard_public(req):
    n = P.zone_count()
    out = {"thermo_count": n,
            "zones": [{"zone": i, "name": zone_names()[i], "zone_type": 0, "thermo_mask": 1 << i, "relay_mask": 1 << i, "ct_mask": 1 << i,
                       "low_fit_c": 120.0} for i in range(n)],
            "relay_names": ["Top", "Middle", "Bottom", "Vent", "", "", "", ""][:8],
            "aux_relays": [4] if P.store.get("aux_vent") else [], "kiln_config_name": "Example kiln",
            "autotune_active": P.state_name() == "autotune"}
    el = P.scen.get("elements")  # AGEFW-2: the element ageing result of the example (none = no key, so no card)
    if isinstance(el, dict) and el.get("state") not in (None, "none"):
        out["elements"] = {k: el.get(k, 0) for k in ("state", "zone", "percent", "counted", "needed", "stage")}
        out["elements"]["zones"] = el.get("zones", 1 << int(el.get("zone", 0)))  # bit mask, as the kiln sends it
        out["elements"]["last_use"] = el.get("last_use", "used")  # the kiln always publishes it (none, used, fault, short, setup, other)
    return out


def elements_restart(req):
    """POST /api/elements/restart (AGEFW-2): like the kiln, refused while a firing or an autotune runs; else the record is empty: the kiln publishes "measuring 0 of 3" at once (AGEFW-3 L9)."""
    if P.state_name() in ("heating", "holding", "paused", "held_back", "autotune"):
        return (409, "application/json", json.dumps({"ok": False, "error": "A firing or an autotune run is under way. Measure again when it has finished."}))
    P.scen["elements"] = {"state": "measuring", "zone": 0, "percent": 0, "counted": 0, "needed": 3, "stage": 0, "zones": 1, "last_use": "none"}
    return {"ok": True}


READINESS = [("network", "Network configured", "/wifi"), ("thermo_count", "Zones (count and channel assignment)", "/settings/zones"),
             ("relays_assigned", "Relays assigned to zones", "/settings/zones"), ("control_mode", "Control mode chosen per zone", "/settings/zones"),
             ("guard_max_temp", "Guard limits (Max temp)", "/settings/zones"), ("profile_saved", "At least one fire profile available", "/profiles"),
             ("autotune", "Autotune run (or gains by hand)", "/settings/zones#azAutotuneCard"),
             ("hardware", "Hardware present and answering", "/diagnostics"), ("safety_commissioned", "Safety processor commissioned", "/safety/commissioning"),
             ("pico_update", "Safety processor firmware version", "/ota"), ("safety_trip", "Safety processor trip status", "/safety")]


RUNTIME_KEYS = ("safety_trip", "hardware", "safety_context", "ct_leak_alarm", "startup", "startup_guard9", "crash_report", "recovery_mode",
                "cfg_fs", "pico_update", "zone_aux_conversion", "safety_link_never_up")


def readiness(req):
    setup = P.scen["setup_complete"]
    down = P.scen["safety_link"] == "down"
    items = []
    for key, label, url in READINESS:
        status_ = "ok" if setup else "not_done"
        detail = "all set" if setup else "set up first"
        if key == "hardware" and down:
            status_, detail = "not_done", "io=up thermo=up safety=down"
        if key == "safety_trip" and P.scen.get("trip"):
            status_, detail = "not_done", "safety trip latched: " + P.scen["trip"]["text"]
        item = {"key": key, "label": label, "status": status_, "detail": detail, "fix_url": url}
        if key in RUNTIME_KEYS:
            item["class"] = "runtime"  # readiness_item_class(): runtime items never count as setup work
        items.append(item)
    return {"items": items}


def run_energy(req):
    el = P.elapsed_s() if P.state_name() != "idle" and P.scen["run"]["profile"] not in (None, "Autotune") else 0
    buckets = [int(ps.KILN_KW * 1000 * max(0.0, ps.duty_base(k * 300 + 150) + 0.05 * math.sin(k)) * 300 / 3600.0) if k * 300 < ps.PLAN_TOTAL_S else 0
               for k in range(el // 300)]
    return {"v": 1, "state": "running" if P.state_name() in ("heating", "holding", "held_back", "paused") else ("none" if el == 0 else "done"),
            "source": "estimated", "elapsed_s": el, "estimated_s": ps.PLAN_TOTAL_S, "measured_s": el, "total_wh": sum(buckets), "bucket_s": 300,
            "buckets": buckets, "bucket_saturated": False, "overflow_wh": 0, "overflow_48h": False, "ended_ago_s": 0, "flags": 0,
            "measured_below_nameplate": False, "measured_high": False, "measured_low": False, "measured_untrusted": False,
            "nameplate_missing": False, "rebased": False}


def rates_get(req):
    return _store("rates", lambda: {"v": 1, "currency": "$", "note": "example rates", "default_price": 2200,
                                   "entries": [{"months": 4095, "days": 127, "start_min": 960, "end_min": 1260, "price": 4200}]})


def rates_post(req):
    cur = rates_get(req)
    b = req.body
    _merge(cur, {k: v for k, v in b.items() if k in ("currency", "note", "default_price")})
    if isinstance(b.get("entries"), list):
        cur["entries"] = b["entries"]
    return ok()


# ---------------------------------------------------------------------------------------------------------------
# profiles

def _segs():
    def sg(t, r, d):
        return {"seg_kind": 0, "target_c": t, "ramp_c_per_hr": r, "dwell_min": d, "io_target": 0, "io_state": 0, "io_blocking": 0,
                "io_leave_on_at_end": 0, "feasibility": "ok"}
    return [sg(600.0, 192.0, 0), sg(900.0, 100.0, 0), sg(1222.0, 80.0, 0), sg(1222.0, 0.0, 30)]


def _user_profiles():
    return _store("profiles", lambda: {0: {"id": 0, "builtin": False, "read_only": False, "name": "Cone 6 glaze", "zone_mask": (1 << P.zone_count()) - 1,
                                           "segment_count": 4, "feasibility": "ok", "exceeds_ceiling": False, "ceiling_note": "",
                                           "slot_rev": 1, "segments": _segs(), "on_off_rules": []},
                                       1: {"id": 1, "builtin": False, "read_only": False, "name": "Bisque cone 04", "zone_mask": (1 << P.zone_count()) - 1,
                                           "segment_count": 4, "feasibility": "ok", "exceeds_ceiling": False, "ceiling_note": "",
                                           "slot_rev": 1, "segments": _segs(), "on_off_rules": []}})


def profiles_list(req):
    out = []
    for i, p in sorted(_user_profiles().items()):
        out.append({"id": p["id"], "builtin": False, "name": p["name"], "zone_mask": p["zone_mask"], "segment_count": len(p["segments"]),
                    "exceeds_ceiling": p["exceeds_ceiling"], "last_run_started_unix_s": 0, "rev_unknown": False})
    return out


BUILTIN = [(100, "Slow bisque cone 04", "04"), (101, "Fast glaze cone 6", "6")]


def profiles_builtin(req):
    return [{"id": i, "builtin": True, "name": n, "code": c, "title": n, "slug": "example-" + c, "url": "https://example.invalid/" + c,
             "hidden": False, "zone_mask": (1 << P.zone_count()) - 1, "segment_count": 4, "feasibility": "ok", "last_run_started_unix_s": 0}
            for i, n, c in BUILTIN]


def _with_heat_zones(p):
    """The two last fields of GET /api/profile (AGEFW-3): the zones that heat in the program and their highest stated maximum (_zone()'s)."""
    return dict(p, heat_zone_mask=p["zone_mask"] & ((1 << P.zone_count()) - 1), heat_zone_max_c=max(_zone(i)["max_temp_c"] for i in range(P.zone_count())))


def profile_detail(req):
    if "id" not in req.query:
        return err("id missing")
    try:
        pid = int(req.query.get("id", ["-1"])[0])
    except ValueError:
        pid = -1
    p = _user_profiles().get(pid)
    if p is None:
        for i, n, c in BUILTIN:
            if i == pid:
                return _with_heat_zones({"id": i, "builtin": True, "read_only": True, "name": n, "code": c, "title": n, "slug": "example-" + c,
                        "url": "https://example.invalid/" + c, "hidden": False, "zone_mask": (1 << P.zone_count()) - 1, "segment_count": 2,
                        "feasibility": "ok", "segments": [{k: v for k, v in s.items() if k in ("seg_kind", "target_c", "ramp_c_per_hr", "dwell_min", "feasibility")} for s in _segs()]})
        return err("no such profile", 404)
    return _with_heat_zones(p)


def profile_post(req):
    profs = _user_profiles()
    b = req.body
    pid = b.get("id")
    try:
        pid = int(pid)
    except (TypeError, ValueError):
        pid = max(profs) + 1 if profs else 0
    p = profs.get(pid) or {"id": pid, "name": "New profile", "builtin": False, "read_only": False, "zone_mask": (1 << P.zone_count()) - 1, "feasibility": "ok",
                           "exceeds_ceiling": False, "ceiling_note": "", "slot_rev": 0, "segments": _segs(), "on_off_rules": []}
    if "name" in b:
        p["name"] = str(b["name"])
    p["slot_rev"] += 1
    p["segment_count"] = len(p["segments"])
    profs[pid] = p
    return ok(id=pid)


def profile_delete(req):
    try:
        _user_profiles().pop(int(req.body.get("id")), None)
    except (TypeError, ValueError):
        pass
    return ok()


def favorites(req):
    return _store("favorites", lambda: {"user_mask": 1, "builtin_mask": 0, "ids": [0]})


def favorite_post(req):
    return ok()


# ---------------------------------------------------------------------------------------------------------------
# zones, settings

def _zone(i):
    return {"index": i, "name": zone_names()[i] if i < len(zone_names()) else "Zone %d" % (i + 1), "relay_mask": 1 << i, "thermo_mask": 1 << i,
            "cal_offset_c": 0.0, "tc_sheath_tau_s": 8.0, "pid_kp": 0.06, "pid_ki": 0.0004, "pid_kd": 4.5, "max_ramp_c_per_hr": 400.0,
            "sanity_rate_c_per_min": 15.0, "control_mode": 1, "max_temp_c": 1260.0, "min_temp_c": 0.0, "heater_window_ms": 10000.0,
            "heater_min_on_ms": 500.0, "heater_min_off_ms": 500.0, "guard_wrong_dir_window_s": 60.0, "guard_wrong_dir_rate_c_per_min": 1.0,
            "guard_off_settle_s": 30.0, "guard_runaway_rate_c_per_min": 12.0, "guard_runaway_margin_c": 25.0, "guard_drift_period_s": 60.0,
            "guard_sensor_fault_debounce_ticks": 3.0, "guard_frozen_window_s": 120.0, "cross_zone_max_delta_c": 120.0,
            "model_k_dc": 900.0, "model_tau_s": 1800.0, "model_dead_time_s": 60.0, "tc_type": 1, "ct_mask": 1 << i, "timing_profile": 0,
            "normal_current_measured": True, "normal_current_a": 36.0, "relay_type": 0, "fuzzy_strength_pct": 0.0, "fuzzy_model_valid": False,
            "zone_type": 0, "failsafe_state": False, "hyst_c": 2.0, "min_on_s": 10, "min_off_s": 10,
            "tuning_valid": True, "tuning_method": 1, "tuning_rule": 1, "tuning_settled": True, "tuning_extrapolation_converged": True,
            "tuning_tau_consistent": True, "tuning_baseline_c": 24.0, "tuning_step_ambient_c": 24.0, "tuning_raw_rise_c": 80.0,
            "tuning_rise_inf_c": 90.0, "tuning_seq": 1, "model_source": 1, "coil_power_w": 2600.0,
            "settings_source_groups": {"limits": 0, "control": 0, "guards": 0, "relaytiming": 0, "tc": 0}, "settings_source": 0,
            "coupling_diag_k_dc": 0.0, "ease_off_window_mult": 1.0, "approach_rate_cap_c_per_hr": 0.0, "error_band_c": 0.0, "rate_band_c_per_s": 0.0,
            "progress_band_c": 0.0, "coupling_c0": 0.0, "coupling_c1": 0.0, "coupling_c2": 0.0}


def zones_get(req):
    n = P.zone_count()
    zs = _store("zones", lambda: [_zone(i) for i in range(n)])
    return {"generation": 7, "thermo_count": n, "relay_count": 8, "max_simultaneous_relays": 3, "continue_on_zone_trip": False,
            "safety_tc_type": 1, "safety_tc_type_known": True, "pc_link_abort_silence_ms": 30000, "heater_window_ms_max": 60000,
            "kiln_volume_l": 85.0, "on_off_hyst_c_default": 2.0, "on_off_min_on_off_s_default": 10, "relay_zone_owned_mask": (1 << n) - 1,
            "safety_wiring": {"link_up": P.scen["safety_link"] == "ok", "tc_temp_valid": True, "tc_temp_c": round(P.max_temp() or 24, 1),
                              "tc_fault": 0, "relay_energized": False, "tc_is_separate_sensor": True},
            "ct_warn_mask": 0, "safety_ceiling": {"target_c": 1260.0, "pico_known": True, "pico_current_c": 1260.0},
            "relay_names": ["Top", "Middle", "Bottom", "Vent", "", "", "", ""],
            "relay_types": [0] * 8,
            "timing_profiles": [{"index": 0, "name": "Standard", "guard_progress_duty_min": 0.3, "guard_progress_window_s": 120.0,
                                 "guard_drift_hysteresis_c": 3.0, "guard_frozen_eps_c": 0.05, "guard_cross_zone_period_s": 30.0,
                                 "bangbang_hysteresis_c": 2.0, "cooling_limited_margin_c": 5.0, "cooling_limited_hold_s": 60.0,
                                 "ramp_lock_band_c": 25.0}],
            "zones": zs, "tc_suspect": [0, 0, 0]}


def zones_post(req):
    zs = zones_get(req)["zones"]
    b = req.body
    try:
        i = int(b.get("zone", b.get("index", 0)))
    except (TypeError, ValueError):
        i = 0
    if 0 <= i < len(zs):
        _merge(zs[i], {k: v for k, v in b.items() if k in zs[i]})
    return ok()


def zones_diag(req):
    return {"generation": 7, "zones": [{"index": i, "model_fit_temp_c": 600.0, "model_fit_ambient_c": 24.0, "loss_source": 0,
                                        "loss_alpha": 0.0, "loss_beta": 0.0, "loss_t_amb_c": 24.0, "loss_t_lo_c": 100.0,
                                        "loss_t_hi_c": 1200.0} for i in range(P.zone_count())]}


def ct_channel_map(req):
    n = P.zone_count()
    return {"mask": (1 << n) - 1, "zone": list(range(n)), "committed_mask": (1 << n) - 1, "committed_zone": list(range(n)),
            "relay": list(range(n)), "committed_relay": list(range(n)), "k_mask": (1 << n) - 1, "k": [1.0] * n}


def sweep_status(req):
    return {"state": "idle", "zone_index": 0, "zones_done": 0, "zones_total": P.zone_count(), "reason": "", "ct_map_derived_mask": 0,
            "ct_map_reason": "", "k_ct_derived_mask": 0, "k_ct_reason": "", "i_normal_pushed_mask": 0, "i_normal_reason": "",
            "summed_unmeasured_mask": 0, "esp_persist_failed": False, "nameplate_mismatch_mask": 0, "nameplate_reason": "", "ct_installed": True}


def aux_outputs(req):
    return _store("aux", lambda: {"ok": True, "enabled_mask": 0, "conflict_mask": 0, "zones_relay_mask": (1 << P.zone_count()) - 1,
                                  "quarantined": False, "relays": [{"relay": r, "enabled": False, "conflicted": False, "quarantined": False, "tc_zone": 0, "hyst_c": 5.0,
                                              "min_on_s": 60, "min_off_s": 60} for r in range(1, 9)]})


def settings_display(req):
    return _store("display", lambda: {"ok": True, "timeout_setting": 0, "keep_on_while_firing": True, "brightness_percent": 80, "display_on_error": False,
                                     "brightness_inert": False, "safe_open_c": 100,
                                     "firing_limit_h": int((P.scen.get("run") or {}).get("limit_h") or 36)})


def settings_display_post(req):
    _merge(settings_display(req), req.body)
    return ok()


def ramp_assist(req):
    return _store("ramp_assist", lambda: {"enabled": False, "stretch_max_pct": 100})


def watchdog_cfg(req):
    return _store("watchdog", lambda: {"ok": True, "panic_disabled": False, "enabled": True})


def sim_get(req):
    return _store("sim", lambda: {"ok": True, "enabled": False})


def setup_progress(req):
    done = P.scen["setup_complete"]
    steps = {str(i): {"state": "done" if done else "pending", "ts": 1700000000 if done else 0, "note": ""} for i in range(11)}
    return _store("setup", lambda: {"version": 1, "steps": steps})


def unit_pref(req):
    u = str(req.body.get("unit", "")).upper()[:1]
    if u in ("C", "F"):
        P.unit = u
        return ok(unit=u)
    return err("unit must be C or F")


def generic_post(req):
    """Settings-style POSTs: the page's normal success answer, and the fields are kept for the next read."""
    key = "post:" + req.path
    _merge(P.store.setdefault(key, {}), req.body)
    return ok()


def stub_ok(req):
    return ok()


# ---------------------------------------------------------------------------------------------------------------
# run control

def exec_start(req):
    p = None
    try:
        pid = int(req.body.get("id", req.body.get("profile_id", 0)))
        p = (_user_profiles().get(pid) or {}).get("name")
    except (TypeError, ValueError):
        pass
    P.start_run(p)
    return ok()


def exec_pause(req):
    P.pause_run()
    return ok()


def exec_resume(req):
    P.resume_run()
    return ok()


def exec_stop(req):
    P.stop_run()
    return ok()


def ack_last_run(req):
    return ok()


# ---------------------------------------------------------------------------------------------------------------
# autotune

AT_PHASE_STATE = {"warming_up": "running", "holding": "running", "relay": "running", "result_ready": "done", "result_refused": "aborted"}


AZ_RES = lambda z, kind, flags: {"zone": z, "kind": kind, "flags": 0, "flag_names": flags, "k": 0.9, "kprime": 0.0012, "tau_s": 1800.0, "l_s": 60.0,
                                 "l_use_s": 60.0, "l_meas_s": 58.0, "tangent_l_s": 55.0, "tangent_ratio": 0.9, "shadow_kp": 0.05, "shadow_ti_s": 400.0,
                                 "alpha": 0.001, "beta": 0.0, "w": 0.05, "ku": 12.0, "tu_s": 300.0, "kp": 0.062, "ti_s": 150.0, "pid_range_c": 40.0,
                                 "ff_k": 0.9, "ff_tau_s": 1800.0, "ff_l_s": 60.0}
CONES = [["022", 586.1], ["04", 1063.0], ["5", 1186.0], ["6", 1222.0], ["10", 1285.0]]


def autotune_get(req):
    a = P.scen.get("autotune")
    n = P.zone_count()
    base = {"state": "idle", "method": "step", "zone": 0, "elapsed_s": 0, "sample_count": 0, "actual_c": P.zone_temp(0) or 0.0,
            "actual_valid": True, "duty": 0.0, "abort_reason": "", "model_valid": False, "model_settled": False, "model_extrapolation_converged": False,
            "model_tau_consistent": False, "k_gain_c_per_duty": 0.0, "tau_s": 0.0, "dead_time_s": 0.0, "baseline_c": 24.0, "final_c": 0.0, "raw_rise_c": 0.0,
            "rise_inf_c": 0.0, "step_ambient_c": 24.0, "proposed_kp": 0.0, "proposed_ki": 0.0, "proposed_kd": 0.0, "rule": "simc", "refusal": "ok",
            "refusal_reason": "", "predicted_max_ramp_c_per_hr": 0.0,
            "relay_valid": False, "relay_ku": 0.0, "relay_tu_s": 0.0, "relay_amplitude_c": 0.0, "relay_cycles_used": 0,
            "relay_reason": "", "relay_model_ok": False, "relay_model_needs_confirm": False, "relay_model_max_start_c": 600.0, "relay_t0_c": 0.0,
            "external_write_reserved": False, "external_write_reserved_zone": 0, "relay_model_note": "",
            "cones": CONES, "t_test_default_c": 600.0, "t_test_max_c": 1100.0}
    if not a or P.store.get("autotune_cleared"):
        return base
    ph = a["phase"]
    az_phase = {"warming_up": 1, "holding": 3, "relay": 4}.get(ph, 0)
    pname = ["none", "bringup", "checkpoint", "dwell", "relay"][az_phase]
    running = ph in ("warming_up", "holding", "relay")
    d = dict(base, state="allzones" if running else "done", method="allzones", elapsed_s=P.elapsed_s(), sample_count=P.elapsed_s() // 10,
             scope="all", az_phase=az_phase, az_phase_name=pname, az_flags=0, temp_unit=P.unit, trace_period_s=30,
             az_dwell_s=600 if ph == "holding" else 0, az_dwell_max_left_s=1200 if ph == "holding" else 0, az_relay_need_s=1800 if ph == "relay" else 0,
             az_restored=False, az_saved_at_s=0, az_store_refusal="", az_save_on_request=False, az_flag_names=[],
             est_remaining_s=P.remaining_s() if running else 0, t_test_c=600.0, t_test_stated_c=600.0, t_test_defaulted=True, long_warmup=False,
             az_tuned_zones=list(range(n)), az_k_i=[0.9] * n, az_w_i=[0.05] * n, az_kprime_dwell=[0.0012] * n, az_l_meas_s=[58.0] * n, az_result=[])
    if ph == "result_ready":
        d["az_result"] = [AZ_RES(z, "full", []) for z in range(n)]
        d["az_save_on_request"] = False
    elif ph == "result_refused":
        d["az_result"] = [AZ_RES(z, "refused", ["refused_loop_weak"]) for z in range(n)]
    return d


def autotune_start(req):
    if req.body.get("scope") != "all":  # as the board: no one-zone start any more
        return err("Autotuning one zone is no longer offered. Start the all-zones autotune instead (scope=all, with a test cone).")
    P.scen["autotune"] = {"phase": "warming_up", "progress": 0.05, "text": "Warming up to the test level", "result": None}
    P.scen["run"] = dict(P.scen["run"], state="autotune", profile="Autotune", segments=0, segment=0)
    P.store.pop("autotune_cleared", None)
    return ok()


def autotune_end(req):
    P.scen["autotune"] = None
    P.scen["run"] = dict(P.scen["run"], state="idle", profile=None)
    P.store["autotune_cleared"] = True
    return ok()


# ---------------------------------------------------------------------------------------------------------------
# update / ota

def update_status(req):
    u = P.scen["update"]
    avail = bool(u["available"]) and not P.store.get("update_installed")
    return {"ok": True, "state": "available" if avail else "up_to_date", "phase": "idle", "available": avail,
            "current_version": "1.2.3", "latest_version": u["version"] if avail else "1.2.3", "version": u["version"] if avail else "1.2.3",
            "notes": "Example release notes: nicer graphs, steadier holds.", "checked_unix_s": int(time.time()) - 3600, "error": "",
            "percent": 0, "bytes": 0, "last_error": ""}


def update_settings(req):
    return _store("update_settings", lambda: {"ok": True, "auto_check": True, "auto_download": False, "channel": "stable", "enabled": True})


def update_stage(req):
    return {"ok": True, "staged": False, "state": "none", "version": "", "bytes": 0, "percent": 0}


def update_fetch(req):
    return {"ok": True, "state": "idle", "phase": "idle", "percent": 0, "bytes": 0, "error": ""}


def update_install(req):
    P.store["update_installed"] = True
    return ok(message="Preview: the update is only played, nothing is installed.")


def ota_esp_status(req):
    return {"ok": True, "status": "idle", "phase": "idle", "percent": 0, "bytes": 0, "version": "1.2.3-preview", "partition": "ota_0",
            "active_slot": "ota_0", "inactive_slot": "ota_1", "inactive_version": "1.2.2", "build_date": "Jan  1 2026", "commit": "preview0",
            "dirty": False, "uptime_s": P.uptime_s(), "recovery_mode": False, "last_update": {"success": True, "version_before": "1.2.2", "version_after": "1.2.3", "uptime_s": 600},
            "downgrade_known": False, "is_downgrade": False}


def ota_pico_status(req):
    down = P.scen["safety_link"] == "down"
    return {"ok": True, "status": "idle", "phase": "idle", "percent": 0, "bytes": 0, "detail": "", "last_error": "",
            "protocol_version_known": not down, "protocol_version": 17, "esp_protocol_version": 17, "image_protocol_version": 17,
            "protocol_min_compatible": 17, "protocol_compatible": not down, "crc32": 0}


def ota_interlock(req):
    return {"ok": True, "blocked": P.state_name() in ("heating", "holding", "held_back", "paused", "autotune"),
            "reason": "A firing is in progress." if P.state_name() in ("heating", "holding", "held_back", "paused", "autotune") else ""}


def played(msg):
    def h(req):
        return ok(message="Preview: " + msg)
    return h


# ---------------------------------------------------------------------------------------------------------------
# diagnostics and misc reads

def kiln_configs(req):
    return _store("kiln_configs", lambda: {"ok": True, "active_id": 0, "max_count": 8, "warning": "",
                                          "configs": [{"id": 0, "name": "Example kiln", "is_active": True, "has_data": True, "diverged": False, "state": "ok"},
                                                      {"id": 1, "name": "Example test kiln", "is_active": False, "has_data": True, "diverged": False, "state": "ok"}],
                                          "pico_half_recapture_pending": False})


def kiln_cfg_apply_status(req):
    return {"ok": True, "state": "idle", "reason": ""}


def thermo_faults(req):
    n = P.zone_count()
    down = P.scen["safety_link"] == "down"
    chans = []
    for i in range(3):
        v = P.zone_temp(i) if i < n else None
        chans.append({"channel": i, "state": "ok" if i < n and v is not None else ("absent" if i >= n else "spi_failed"),
                      "fault_status": 0 if v is not None else 1, "fault_pin": False, "cj_c": 31.5, "age_ms": 120, "stale": False})
    safety = {"state": "no_link", "link_up": False} if down else {
        "state": "ok", "link_up": True, "link_age_ms": 250, "tc_c": round((P.max_temp() or 24) + 2.0, 2), "cj_c": 33.1, "fault_status": 0,
        "not_installed": False, "injected": False, "cj_valid_known": True, "cj_valid": True, "tc_is_separate_sensor": True}
    return {"shown": "wired_channels", "channel_count": 3, "channels": chans, "safety": safety}


def board_temps(req):
    return {"esp32_c": 41.0, "thermo_cj_c": [31.5, 31.7, 31.9], "cpu_mhz": 240}


def empty_ok_list(req):
    return []


def firing_history(req):
    return {"ok": True, "runs": [], "records": []}


def firing_trace(req):
    return {"ok": True, "points": []}


def crash_report(req):
    return {"present": False, "clear_in_progress": False, "boot_history": [
        {"seq": 12, "reset_reason": "power_on", "prev_uptime_s": 86400, "prev_uptime_known": True, "dump_id": 0, "has_crash": False,
         "fw": "1.2.3-preview", "time": 1790000000, "repeat": 0}], "trip_history": [], "trip_history_dropped": 0}


def boot_guard(req):
    return {"ok": True, "state": "ok", "boot_count": 1, "needs_ack": False, "recovery_mode": False}


def cfgfs(req):
    items = [{"name": n, "file_backed": True, "file_rev": 3, "nvs_backed": False, "nvs_rev": 0, "diverged": False, "nvs_stale": False,
              "migration_deferred": False} for n in ("zones", "kiln_cfg_store", "unit_pref", "profiles", "ramp_assist", "display_power", "tz")]
    return {"mounted": True, "status": "ok", "capacity": {"known": True, "total_bytes": 262144, "used_bytes": 40960, "free_bytes": 221184},
            "degraded_count": 0, "degraded": [], "conditions_count": 0, "conditions": [], "file_count": 3,
            "files": [{"name": "zones.json", "size_bytes": 2048}, {"name": "profiles_0.bin", "size_bytes": 512}, {"name": "rates.json", "size_bytes": 300}],
            "subdirs": [], "tmp_entries_now": 0, "dual_write": {"write_mode": "cfg_only", "items": items}, "nvs_only": [], "nvs_permanent": ["wifi_creds"],
            "dual_write_window": {"known": True, "consecutive_clean_boots": 5, "clean_boots_target": 3, "firing_complete": True,
                                  "restore_verified": True, "window_may_close": True},
            "format": {"known": False}}


def cfgfs_format_pending(req):
    return {"ok": True, "pending": False}


def partitions(req):
    return {"running": "ota_0", "partitions": [
        {"label": "ota_0", "type": 0, "subtype": 16, "offset": 65536, "size": 3407872, "encrypted": False},
        {"label": "ota_1", "type": 0, "subtype": 17, "offset": 3473408, "size": 3407872, "encrypted": False}]}


def csv_example(req):
    return (200, "text/csv", b"time_s,temp_c\n0,24\n60,27\n120,30\n")


def download_example(req):
    return (200, "application/json", json.dumps({"preview_example": True, "note": "Example file; not a backup."}).encode())


def diag_bundle(req):
    return (200, "application/octet-stream", b"PREVIEW EXAMPLE BUNDLE\n")


def danger(req):
    return {"active": False, "remaining_ms": 0, "safety_relay_known": P.scen["safety_link"] == "ok", "safety_relay_energized": False,
            "heating_enabled_known": P.scen["safety_link"] == "ok", "heating_enabled": True, "heat_requested": False}


def dualwrite(req):
    return {"consecutive_clean_boots": 5, "clean_boots_target": 3, "firing_complete": True, "restore_verified": True, "window_may_close": True}


def _params():
    import re as _re, os as _os
    from serve_paths import DRV
    out = []
    try:
        with open(_os.path.join(DRV, "safety", "safety_cfg_store.c"), encoding="utf-8", errors="replace") as fh:
            src = fh.read()
        tmap = {"BOOL": "bool", "U8": "u8", "U16": "u16", "F32": "f32"}
        for m in _re.finditer(r'\{\s*(0x[0-9A-Fa-f]+),\s*KILNLINK_PARAM_TYPE_(\w+),\s*"([^"]+)"\s*\}', src):
            t = tmap.get(m.group(2), "u8")
            p = {"id": int(m.group(1), 16), "name": m.group(3), "type": t, "set": True}
            p["value"] = {"bool": True, "u8": 1, "u16": 100, "f32": 100.0}[t]
            if m.group(3) == "abs_max_temp_c":
                p["value"] = 1300.0
            out.append(p)
    except OSError:
        pass
    return out


def safety_commissioning(req):
    down = P.scen["safety_link"] == "down"
    return _store("safety_comm", lambda: {"link_up": not down, "cached_config_crc": 43690, "stale": down, "commissioned": P.scen["setup_complete"],
                                          "dev_tools_enabled": False, "unset_reporting_reliable": True, "tc_not_installed": False, "tc_injected": False,
                                          "borrowed_known": True, "borrowed": False, "tc_config_reasserted_known": True, "tc_config_reasserted": False,
                                          "pico_active_slot": "A", "relay_type": "ssr",
                                          "ct_cal": [{"has_value": True, "a_fs": 50.0, "zero_mv": 1650.0, "source": "manual", "trim_offset_a": 0.0, "trim_gain": 1.0}
                                                     for _ in range(3)],
                                          "rate_guard_provenance": {"has_value": False}, "params": _params()})


def ct_guided(req):
    return {"ok": True, "state": "idle", "step": 0, "step_count": 0, "steps": []}


def rate_guard_auto(req):
    return {"ok": True, "enabled": False}


def adaptive_tune(req):
    return {"zones": [{"zone": i, "enabled": False, "observation_count": 0, "observations_lifetime": 0, "has_applied": False, "prior_k_dc": 0.0,
                       "applied_k_dc": 0.0, "delta_pct": 0.0, "last_profile_id": 0, "last_applied_unix_s": 0, "refusal": "none",
                       "joint_observations": 0, "coupled_attempted": False, "coupled_applied": False, "coupled_cells_changed": 0,
                       "coupled_refusal": "none", "ki_verdict": 0, "ki_correction_pct": 0.0, "ki_applied": False, "ki_refusal": "none",
                       "k_dc_ratio": None, "elements_weak": False, "k_dc_frozen": False, "revert_available": False} for i in range(P.zone_count())]}


def live_profile(req):
    return {"active": False, "origin_id": 0, "origin_is_builtin": False, "working_id": -1, "generation": 0, "editable_from_segment": 0,
            "pending_decision": False, "last_refusal": None}


def logs_text(req):
    return (200, "text/plain", b"Example log line 1\nExample log line 2\n")


def trace_csv(req):
    return (200, "text/csv", b"t_s,temp_c\n0,24\n60,30\n")


def wifi_status(req):
    return {"mode": "home", "state": "sta_connected", "ssid": "Example network", "sta_connected": True, "sta_ip": "192.0.2.10", "ap_ssid": "Kiln-Setup",
            "ap_password": "", "sta_rssi": -52, "ap_clients": 0, "ip_mode": "dhcp", "static_ip": "", "static_netmask": "", "static_gateway": "",
            "static_dns": "", "static_dns2": "", "ap_password_known": False, "ap_password_set": True, "ap_pending_teardown": False,
            "saved_nets_refused": False}


def wifi_scan(req):
    return [{"ssid": "Example network", "rssi": -52, "secure": True}, {"ssid": "Example guest", "rssi": -70, "secure": False}]


def wifi_networks(req):
    return [{"ssid": "Example network", "saved": True, "in_range": True, "rssi": -52, "secure": True, "connected": True},
            {"ssid": "Example guest", "saved": False, "in_range": True, "rssi": -70, "secure": False, "connected": False}]


# ---------------------------------------------------------------------------------------------------------------
# route table: (method, path) -> handler. Every route of route_tier_table.h must be in here or in SPECIAL.

ROUTES = {
    ("GET", "/api/auth/session"): session, ("POST", "/api/auth/login"): login, ("POST", "/api/auth/logout"): logout,
    ("POST", "/api/auth/session/extend"): session_extend, ("POST", "/api/auth/forgot"): stub_ok, ("POST", "/api/auth/reset"): stub_ok,
    ("POST", "/api/auth/bootstrap_password"): login, ("GET", "/api/auth/config"): auth_config, ("POST", "/api/auth/security"): generic_post,
    ("GET", "/api/auth/totp_status"): auth_totp_status,
    ("GET", "/api/status"): status, ("GET", "/api/profile_exec"): profile_exec, ("GET", "/api/dashboard_public"): dashboard_public, ("POST", "/api/elements/restart"): elements_restart,
    ("GET", "/api/readiness"): readiness, ("GET", "/api/history.csv"): history_csv, ("GET", "/api/profile_plan"): profile_plan,
    ("GET", "/api/rates"): rates_get, ("POST", "/api/rates"): rates_post, ("GET", "/api/run_energy"): run_energy,
    ("GET", "/status"): wifi_status, ("GET", "/scan"): wifi_scan, ("GET", "/networks"): wifi_networks,
    ("POST", "/provision"): stub_ok, ("POST", "/forget"): stub_ok, ("POST", "/ip_config"): stub_ok,
    ("POST", "/api/profile_exec/start"): exec_start, ("POST", "/api/profile_exec/stop"): exec_stop,
    ("POST", "/api/profile_exec/pause"): exec_pause, ("POST", "/api/profile_exec/resume"): exec_resume,
    ("POST", "/api/profile_exec/ack_last_run"): ack_last_run,
    ("GET", "/api/profile"): profile_detail, ("POST", "/api/profile"): profile_post, ("GET", "/api/profiles"): profiles_list,
    ("GET", "/api/profiles/builtin"): profiles_builtin, ("GET", "/api/profiles/favorites"): favorites, ("GET", "/api/profile/export"): download_example,
    ("POST", "/api/profile/delete"): profile_delete, ("POST", "/api/profile/import"): stub_ok, ("POST", "/api/profile/builtin/hide"): stub_ok,
    ("POST", "/api/profile/builtin/restore"): stub_ok, ("POST", "/api/profile/favorite"): favorite_post,
    ("GET", "/api/kiln_configs"): kiln_configs, ("GET", "/api/kiln_configs/export"): download_example,
    ("GET", "/api/kiln_configs/apply_status"): kiln_cfg_apply_status,
    ("POST", "/api/kiln_configs/apply"): stub_ok, ("POST", "/api/kiln_configs/clone"): stub_ok, ("POST", "/api/kiln_configs/delete"): stub_ok,
    ("POST", "/api/kiln_configs/import"): stub_ok, ("POST", "/api/kiln_configs/rename"): stub_ok, ("POST", "/api/kiln_configs/save"): stub_ok,
    ("POST", "/api/kiln_configs/quarantine_clear"): stub_ok,
    ("POST", "/api/zones"): zones_post, ("GET", "/api/zones"): zones_get, ("POST", "/api/zones/pid"): zones_post,
    ("POST", "/api/zones/current_sweep/start"): stub_ok, ("POST", "/api/zones/current_sweep/abort"): stub_ok,
    ("GET", "/api/zones/current_sweep/status"): sweep_status, ("GET", "/api/zones/ct_channel_map"): ct_channel_map,
    ("GET", "/api/zones_diag"): zones_diag, ("GET", "/api/control"): profile_exec,
    ("POST", "/api/settings/tz"): generic_post, ("POST", "/api/settings/display_power"): settings_display_post,
    ("GET", "/api/settings/display_power"): settings_display,
    ("GET", "/api/aux_outputs"): aux_outputs, ("POST", "/api/aux_outputs"): generic_post, ("POST", "/api/aux_outputs/manual"): stub_ok,
    ("POST", "/api/unit_pref"): unit_pref,
    ("POST", "/api/watchdog_cfg"): generic_post, ("GET", "/api/watchdog_cfg"): watchdog_cfg,
    ("POST", "/api/ramp_assist"): generic_post, ("GET", "/api/ramp_assist"): ramp_assist,
    ("POST", "/api/sim"): generic_post, ("GET", "/api/sim"): sim_get,
    ("POST", "/api/setup/progress"): generic_post, ("GET", "/api/setup/progress"): setup_progress,
    ("POST", "/api/safety/clear_trip"): stub_ok, ("POST", "/api/safety/test_trip"): stub_ok,
    ("POST", "/api/safety/commissioning"): generic_post, ("GET", "/api/safety/commissioning"): safety_commissioning,
    ("POST", "/api/safety/commissioning/bench_preset"): stub_ok, ("POST", "/api/safety/commissioning/ct_auto_zero"): stub_ok,
    ("POST", "/api/safety/commissioning/ct_cal"): stub_ok, ("POST", "/api/safety/commissioning/ct_guided_cal"): stub_ok,
    ("GET", "/api/safety/commissioning/ct_guided_cal"): ct_guided, ("POST", "/api/safety/commissioning/ct_trim"): stub_ok,
    ("POST", "/api/safety/commissioning/relay_type"): stub_ok, ("POST", "/api/safety/log_level"): stub_ok,
    ("POST", "/api/safety/rate_guard/auto"): generic_post, ("GET", "/api/safety/rate_guard/auto"): rate_guard_auto,
    ("POST", "/api/estop/verify"): stub_ok, ("POST", "/api/relay_cycles/reset"): stub_ok, ("POST", "/api/relay_cycles/restore"): stub_ok,
    ("GET", "/api/thermo/faults"): thermo_faults, ("GET", "/api/board_temps"): board_temps,
    ("GET", "/api/firing_history"): firing_history, ("GET", "/api/firing_trace"): firing_trace,
    ("POST", "/api/autotune/start"): autotune_start, ("POST", "/api/autotune/accept"): autotune_end, ("POST", "/api/autotune/abort"): autotune_end,
    ("POST", "/api/adaptive_tune/enable"): stub_ok, ("POST", "/api/adaptive_tune/revert"): stub_ok,
    ("GET", "/api/autotune"): autotune_get, ("GET", "/api/autotune/trace.csv"): trace_csv,
    ("GET", "/api/adaptive_tune"): adaptive_tune,
    ("GET", "/api/logs/autotune"): logs_text, ("GET", "/api/logs/firing"): logs_text,
    ("POST", "/api/diagnostics/danger/enable"): stub_ok, ("POST", "/api/diagnostics/danger/relay"): stub_ok,
    ("POST", "/api/diagnostics/danger/start"): stub_ok, ("POST", "/api/diagnostics/danger/stop"): stub_ok, ("GET", "/api/diagnostics/danger"): danger,
    ("POST", "/api/ota/esp"): played("the firmware file is not sent anywhere."), ("POST", "/api/ota/esp/rollback"): played("rollback only played."),
    ("POST", "/api/ota/esp/recovery_exit"): played("recovery exit only played."), ("POST", "/api/ota/esp/recovery_boot"): played("recovery boot only played."),
    ("POST", "/api/ota/esp/boot_guard_reset"): played("boot guard reset only played."),
    ("POST", "/api/ota/pico"): played("the safety processor image is not sent anywhere."), ("POST", "/api/ota/pico/rollback"): played("rollback only played."),
    ("POST", "/api/factory_reset"): played("nothing was reset."), ("POST", "/api/cfgfs/format_confirm"): played("nothing was formatted."),
    ("POST", "/api/cfgfs/discard_rejected"): stub_ok, ("POST", "/api/sw_reset"): played("the restart is only played."),
    ("POST", "/api/update/stage"): stub_ok, ("POST", "/api/update/stage/clear"): stub_ok, ("GET", "/api/update/stage"): update_stage,
    ("GET", "/api/update/settings"): update_settings, ("POST", "/api/update/settings"): lambda r: (_merge(update_settings(r), r.body), ok())[1],
    ("POST", "/api/update/install"): update_install, ("GET", "/api/update/status"): update_status, ("POST", "/api/update/check"): update_status,
    ("POST", "/api/update/download"): stub_ok, ("GET", "/api/update/fetch"): update_fetch, ("POST", "/api/update/fetch/cancel"): stub_ok,
    ("GET", "/api/cfgfs/file"): download_example, ("POST", "/api/cfgfs/file"): stub_ok, ("POST", "/api/backup/import"): played("nothing was restored."),
    ("POST", "/api/crash_report/ack"): stub_ok, ("POST", "/api/crash_report/clear"): stub_ok,
    ("GET", "/api/ota/interlock"): ota_interlock, ("GET", "/api/ota/pico/status"): ota_pico_status,
    ("GET", "/api/ota/pico/rollback/status"): ota_pico_status, ("GET", "/api/ota/esp/status"): ota_esp_status,
    ("GET", "/api/cfgfs"): cfgfs, ("GET", "/api/cfgfs/format_pending"): cfgfs_format_pending,
    ("GET", "/api/dualwrite_window"): dualwrite, ("POST", "/api/dualwrite_window/restore_verified"): stub_ok,
    ("GET", "/api/partitions"): partitions, ("GET", "/api/diag/bundle"): diag_bundle, ("GET", "/api/backup/export"): download_example,
    ("GET", "/api/crash_report"): crash_report, ("GET", "/api/boot_guard"): boot_guard,
    ("GET", "/api/coredump/info"): lambda r: {"ok": True, "present": False}, ("GET", "/api/coredump/chunk"): download_example,
    ("GET", "/api/debug/lwip_stats"): lambda r: {"ok": True}, ("GET", "/api/diagnostics/timing"): lambda r: {"ok": True},
    ("GET", "/api/saftyfw_stack_margin"): lambda r: {"ok": True}, ("GET", "/api/nvs/keys"): lambda r: {"ok": True, "keys": []},
    ("GET", "/api/profile/live"): live_profile, ("POST", "/api/profile/live/fork"): stub_ok, ("POST", "/api/profile/live"): stub_ok,
    ("POST", "/api/profile/live/decide"): stub_ok, ("POST", "/api/profile/live/witness"): stub_ok,
}
