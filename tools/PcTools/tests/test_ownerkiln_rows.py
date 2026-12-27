"""The ownerkiln rows driver decodes result flags with the firmware's own name tables (parsed from the sources, never a hand copy)."""
import importlib.util
import os
import re

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
DRV = os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "ownerkiln_rows.py")
spec = importlib.util.spec_from_file_location("ownerkiln_rows", DRV)
rows = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rows)

HDR = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "control", "autotune_engine.h")
HTTP = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "http", "dashboard_autotune_http.c")


def _c_table(name):
    c = open(HTTP, encoding="utf-8", errors="replace").read()
    body = re.search(r"%s\[\]\s*=\s*\{(.*?)\n\};" % name, c, re.S).group(1)
    return re.findall(r"\{(AUTOTUNE_AZ_\w+),\s*\"(\w+)\"\}", body)


def test_run_and_result_tables_equal_the_firmware_tables():
    defs = {n: int(v, 16) for n, v in re.findall(r"#define\s+(AUTOTUNE_AZ_(?:FLAG|RF)_\w+)\s+(0x[0-9A-Fa-f]+)u", open(HDR, encoding="utf-8", errors="replace").read())}
    for tab, mine in (("k_az_flag_names", rows.AZ_FLAGS), ("k_az_res_flag_names", rows.RF_FLAGS)):
        want = {defs[m]: n for m, n in _c_table(tab)}
        assert mine == want and len(want) >= 20
    # every run flag bit of the header has a name in the JSON table (a new flag the status page cannot name would be decoded as unnamed)
    named = set(rows.AZ_FLAGS) | set(rows.RF_FLAGS)
    assert {v for k, v in defs.items() if k.startswith("AUTOTUNE_AZ_FLAG_")} <= set(rows.AZ_FLAGS)
    assert {v for k, v in defs.items() if k.startswith("AUTOTUNE_AZ_RF_")} <= set(rows.RF_FLAGS)
    assert named


def test_decode_uses_the_right_table_per_kind():
    assert rows.decode(0x4000, rows.AZ_FLAGS) == "reach_stop"          # run flag REACH_STOP
    assert rows.decode(0x4000, rows.RF_FLAGS) == "operator_stop"       # the same bit means something else in a result's flags
    assert rows.decode(0x20, rows.RF_FLAGS) == "gains_out_of_bounds"
    assert rows.decode(0x20, rows.AZ_FLAGS) == "cp_estimate"
    assert rows.decode(0, rows.AZ_FLAGS) == "none"


def _main_with(argv):
    import sys
    old = sys.argv
    sys.argv = ["ownerkiln_rows.py", "x", "--out", "x"] + argv
    try:
        rows.main()
    finally:
        sys.argv = old


def test_a_zone_count_without_a_valid_mapping_is_refused():
    import pytest
    for z in ("2", "0", "4"):
        with pytest.raises(SystemExit) as e:
            _main_with(["--bracket", "nom", "--zones", z])
        assert "no valid mapping" in str(e.value) and "ONEZ-PLANT" in str(e.value)


def test_the_one_zone_mapping_is_dispatched_not_refused(monkeypatch, tmp_path):
    seen = {}
    monkeypatch.setattr(rows, "onezone_rows", lambda a: seen.update(zones=a.zones, tc=a.tc, bracket=a.bracket))
    _main_with(["--bracket", "high", "--zones", "1", "--tc", "top", "--out", str(tmp_path)])
    assert seen == {"zones": "1", "tc": "top", "bracket": "high"}


def test_the_thermocouple_switch_is_refused_on_the_three_zone_plant():
    import pytest
    with pytest.raises(SystemExit) as e:
        _main_with(["--bracket", "nom", "--zones", "3", "--tc", "top"])
    assert "--tc only applies to the one-zone plant" in str(e.value)


ONEZ = os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "rows_onez")


def test_the_committed_one_zone_rows_ran_one_engine_and_one_executor_zone():
    import glob
    ats = sorted(glob.glob(os.path.join(ONEZ, "at_*.txt")))
    fires = sorted(glob.glob(os.path.join(ONEZ, "fire_*.txt")))
    assert len(ats) == 16 and len(fires) == 32  # 4 brackets x sensor on / off x (2 autotune levels | 2 cones x with and without a safety thermocouple)
    for f in ats:
        t = open(f).read()
        assert re.search(r"ONEZ run: .*zones 1,", t), f                     # the engine ran one zone
        assert re.search(r"ONEZ_SECTIONS autotune: .*engine zones 1\b", t), f
        assert len(re.findall(r"result zone \d ", t)) == 1, f              # one result
    for f in fires:
        t = open(f).read()
        assert re.search(r"executor zones 1, plant zone_count 1", t), f     # the executor ran one zone on a one-zone plant
        assert re.search(r"the one thermocouple is section 1 ", t), f       # the mid tube thermocouple


def test_one_zone_firing_row_reports_sections_trips_and_an_infinite_cone():
    ok = ("ROW h10 cone 6 | variant 3 ctot 22000 | end of run 36000 s = 10.000 h (end of hold 10.000 h) | finished 1 faulted 0 | wall 1 s for 1 ticks\n"
          "RESULT h10 cone 6 hours 10.000 cone_bot_mid_top +0.10 +0.00 +0.00 peakS 1200 0 0 trips 0\n"
          "ONEZ_SECTIONS true face node bot/mid/top: cone_end -0.50 +0.10 -1.20 peakS 1190 1200 1170 C; the one thermocouple is section 1 (0 bottom 1 mid 2 top); executor zones 1, plant zone_count 1\n")
    r = rows.onez_firing_row(ok)
    assert "finished, 10 h 00 min" in r and "top / mid / bot -1.20 / +0.10 / -0.50" in r and "mid section" in r and "executor zones 1, plant zone_count 1" in r
    bad = ("ROW h10 cone 6 | variant 3 ctot 22000 | end of run 587 s = 0.163 h (end of hold 0.163 h) | finished 0 faulted 1 | wall 1 s for 1 ticks\n"
           "RESULT h10 cone 6 hours 0.163 cone_bot_mid_top -inf +0.00 +0.00 peakS 152 0 0 trips 2\n"
           "ONEZ_SECTIONS true face node bot/mid/top: cone_end -inf -inf -inf peakS 125 152 153 C; the one thermocouple is section 1 (0 bottom 1 mid 2 top); executor zones 1, plant zone_count 1\n"
           "TRIP h10 cone 6 t=587 s (0.163 h) zone 0 guard 3 (G3 runaway/weld) RUN-FAULT: heat commanded off 274s but temperature rose 20.0C [true sensor node 45 55 57 C]\n")
    r = rows.onez_firing_row(bad)
    assert "FAULTED and aborted" in r and "guard 3 (G3 runaway/weld)" in r and "-inf" in r


def test_one_zone_firing_row_names_the_finish_short_end_of_a_stalled_kiln_with_a_safety_thermocouple():
    t = ("ROW h10 cone 6 | variant 3 ctot 22000 | end of run 39244 s = 10.901 h (end of hold 10.901 h) | finished 1 faulted 0 | wall 1 s for 1 ticks\n"
         "RESULT h10 cone 6 hours 10.901 cone_bot_mid_top -11.89 +0.00 +0.00 peakS 1029 0 0 trips 0\n"
         "ONEZ_SECTIONS true face node bot/mid/top: cone_end -12.92 -11.89 -16.40 peakS 1018 1029 976 C; the one thermocouple is section 1 (0 bottom 1 mid 2 top); executor zones 1, plant zone_count 1\n"
         "FINSHORT guard 1 safety thermocouple end (finished short, no trip) at 39244 s\n")
    r = rows.onez_firing_row(t)
    assert r.startswith("finished,") and "FINSHORT guard 1 safety thermocouple end" in r and "trips 0: none" in r


def test_the_one_zone_driver_runs_the_firings_with_and_without_a_safety_thermocouple_and_no_oracle(tmp_path, monkeypatch):
    calls = []

    def fake_run(exe, env, log, keep):
        calls.append((os.path.basename(exe), dict(env)))
        if "tube_study" in exe:
            return ('autotune: state 5 (DONE) flags 0x5010C, ended at 52290 s (14.53 h), T_test 1222 C, dwell 5400 s, peak 1224 C, reason "x"\n'
                    "RXPLANT variant 3 ctot 22000 ct 1 maxramp 300\nRXZ 0 kp 0.0160 ki 0.000003 kd 0 dtau 30 b 1 range 25\n")
        return "no result\n"

    monkeypatch.setattr(rows, "run", fake_run)
    import types
    a = types.SimpleNamespace(exe_dir="x", out=str(tmp_path), bracket="nom", ct="on", tc="mid", rows="at,fire", zones="1")
    rows.onezone_rows(a)
    tube = [c for c in calls if "tube_study" in c[0]]
    rx = [c for c in calls if "realexec" in c[0]]
    assert len(tube) == 2 and len(rx) == 4                       # two autotune levels, cone 6 and cone 04 with and without J7
    assert sum(1 for c in rx if c[1].get("RX_J7SRC") == "1" and c[1].get("RX_J7_SHADOW") == "1") == 2
    assert sum(1 for c in rx if "RX_J7SRC" not in c[1]) == 2
    assert all(c[1]["RX_ONEZONE"] == "1" for c in rx) and all(c[1]["KILN_ONEZONE"] == "1" for c in tube)
    assert not any("KILN_ORACLE_RXZ" in c[1] for c in calls)      # the continuous-duty oracle rows are gone
    assert not [f for f in os.listdir(str(tmp_path)) if "oracle" in f]


def test_loader_fails_loudly_on_a_mask_without_a_name(tmp_path):
    import shutil
    import pytest
    for rel in (("control", "autotune_engine.h"), ("http", "dashboard_autotune_http.c")):
        d = tmp_path / "firmware" / "KilnFW" / "App" / "drivers" / rel[0]
        d.mkdir(parents=True, exist_ok=True)
        shutil.copy(os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", *rel), d / rel[1])
    hdr = tmp_path / "firmware" / "KilnFW" / "App" / "drivers" / "control" / "autotune_engine.h"
    hdr.write_text(hdr.read_text(encoding="utf-8", errors="replace") + "\n#define AUTOTUNE_AZ_FLAG_NEWTHING 0x20000000u\n", encoding="utf-8")
    with pytest.raises(RuntimeError, match="NEWTHING"):
        rows.load_flag_tables(str(tmp_path))


def test_trip_line_format_keeps_the_run_fault_pattern_and_the_bracket_at_the_end():
    src = open(os.path.join(REPO, "firmware", "KilnFW", "App", "test", "sim_realexec.c"), encoding="utf-8", errors="replace").read()
    line = [l for l in src.splitlines() if l.startswith('        printf("TRIP %s t=')][0]
    assert '%s%s: %s [true sensor node %.0f %.0f %.0f C]\\n"' in line
    out = open(os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "rows_r6", "fire_high_ctoff.txt"), encoding="utf-8").read()
    assert "true sensor node then 1098 1093 1079 C" in rows.firing_row(out)
    sample = "TRIP row t=48327 s (13.424 h) zone 0 guard 1 (heating failed) RUN-FAULT: rose 2.25 C [true sensor node 1093 1089 1075 C]"
    assert re.search(r".*?RUN-FAULT: (.*)$", sample).group(1).startswith("rose 2.25 C")


# ---- the storable mirror (round 7): saving is all or nothing, a RELAY_SKIPPED-only run is saveable on request, never automatic ----
RULE_H = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "control", "autotune_engine.h")
RULE_OK = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "control", "autotune_az_result_ok.h")
F = rows._DEFS


def _norm(t):
    return re.sub(r"\s+", " ", t)


def test_save_rule_mirror_is_pinned_to_the_firmware_source():
    h = _norm(open(RULE_H, encoding="utf-8", errors="replace").read())
    ok = _norm(open(RULE_OK, encoding="utf-8", errors="replace").read())
    # the three expressions the mirror reproduces, verbatim
    assert ("return ((f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) != 0u || (f & AUTOTUNE_AZ_FLAG_LOW_LEVEL) != 0u) && (f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS & ~AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS) == 0u && "
            "(f & AUTOTUNE_AZ_FLAG_DWELL_DONE) != 0u && (f & AUTOTUNE_AZ_FLAG_NOT_SOAKED) == 0u;") in h
    assert "autotune_az_flags_accept_ok(uint32_t f) { return (f & AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS) == 0u || autotune_az_flags_save_on_request(f); }" in h
    assert "if (r->kind != AUTOTUNE_AZ_RES_FULL && r->kind != AUTOTUNE_AZ_RES_QUICK && r->kind != AUTOTUNE_AZ_RES_SKIPPED) return false;" in ok
    assert "if (r->flags & (AUTOTUNE_AZ_RF_BOUNDS | AUTOTUNE_AZ_RF_NO_L | AUTOTUNE_AZ_RF_REF_LOOP_WEAK)) return false;" in ok
    # the parsed masks equal the macro lists
    assert rows.SAVE_RULE["request"] == F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"] | F["AUTOTUNE_AZ_FLAG_RELAY_TIME"] | F["AUTOTUNE_AZ_FLAG_T_TEST_BUDGET"]
    assert rows.SAVE_RULE["block"] & F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"] and rows.SAVE_RULE["block"] & F["AUTOTUNE_AZ_FLAG_REACH_STOP"]
    assert rows.SAVE_RULE["bad_rf"] == F["AUTOTUNE_AZ_RF_BOUNDS"] | F["AUTOTUNE_AZ_RF_NO_L"] | F["AUTOTUNE_AZ_RF_REF_LOOP_WEAK"]
    # kind numbers the mirror uses (FULL 1, SKIPPED 2, QUICK 3, REFUSED 4)
    for n, v in (("FULL", 1), ("SKIPPED", 2), ("QUICK", 3), ("REFUSED", 4)):
        assert re.search(r"#define AUTOTUNE_AZ_RES_%s\s+%du" % (n, v), open(RULE_H, encoding="utf-8", errors="replace").read())


GOOD = (1, 0x0, 0.035, 342.0)
SK = (2, 0x0, 0.02, 3000.0)
REF = (4, F["AUTOTUNE_AZ_RF_BOUNDS"], float("nan"), float("nan"))
DD = F["AUTOTUNE_AZ_FLAG_DWELL_DONE"]


def test_storable_class_cases():
    sc = rows.storable_class
    assert sc(True, DD, [GOOD, GOOD, GOOD]) == "automatic"
    # a RELAY_SKIPPED run is saveable on request only, never automatic
    assert sc(True, DD | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"], [SK, SK, SK]) == "on request"
    assert sc(True, DD | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"] | F["AUTOTUNE_AZ_FLAG_RELAY_TIME"] | F["AUTOTUNE_AZ_FLAG_T_TEST_BUDGET"], [SK, SK, SK]) == "on request"
    # ATLOWLVL: the low-level flag is in neither list; alone it makes a measured, soaked run "on request", it never overrides another blocker
    LL = F["AUTOTUNE_AZ_FLAG_LOW_LEVEL"]
    assert sc(True, DD | LL, [SK, SK, SK]) == "on request"
    assert sc(True, DD | LL | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"], [SK, SK, SK]) == "on request"
    assert sc(True, LL, [SK, SK, SK]) == "automatic" or sc(True, LL, [SK, SK, SK]) == "no"  # no dwell: not the low-level rule (never "on request")
    assert sc(True, LL, [SK, SK, SK]) != "on request"
    assert sc(True, DD | LL | F["AUTOTUNE_AZ_FLAG_REACH_STOP"], [SK, SK, SK]) == "no"
    assert sc(True, DD | LL | F["AUTOTUNE_AZ_FLAG_NOT_SOAKED"], [SK, SK, SK]) != "on request"
    # all or nothing: one REFUSED zone refuses the whole set (the nom default level: REFUSED / FULL / REFUSED stores nothing)
    assert sc(True, DD, [REF, GOOD, REF]) == "no"
    assert sc(True, DD, [GOOD, GOOD, REF]) == "no"
    assert sc(True, DD, [GOOD, GOOD, (4, 0, 0.03, 300.0)]) == "no"  # a REFUSED kind alone (finite gains, no result flag) refuses the set
    assert sc(True, DD | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"], [SK, SK, REF]) == "no"
    # other blocking flags, not soaked, no dwell, an aborted run
    assert sc(True, DD | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"] | F["AUTOTUNE_AZ_FLAG_REACH_STOP"], [SK, SK, SK]) == "no"
    assert sc(True, DD | F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"] | F["AUTOTUNE_AZ_FLAG_NOT_SOAKED"], [SK, SK, SK]) == "no"
    assert sc(True, F["AUTOTUNE_AZ_FLAG_RELAY_SKIPPED"], [SK, SK, SK]) == "no"
    assert sc(False, DD, [GOOD, GOOD, GOOD]) == "no"
    assert sc(True, DD, [GOOD, GOOD, (1, F["AUTOTUNE_AZ_RF_BOUNDS"], 0.03, 300.0)]) == "no"
    assert sc(True, DD, [GOOD, GOOD, (1, 0, float("nan"), float("nan"))]) == "no"


def test_regenerated_summary_rows_carry_the_storable_field():
    d = os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "rows_r6")
    s = "\n".join(l for l in open(os.path.join(d, "rows_summary.txt"), encoding="utf-8").read().splitlines() if not l.startswith("#"))
    assert "stored gains" not in s and "STORABLE" not in s
    # nom default level (REFUSED / FULL / REFUSED) stores nothing; high and asrun default level sets are saveable on request
    nom = [l for l in s.splitlines() if l.startswith("nom | 3 zones | sensor ON") and "default level" in l and "AUTOTUNE" in l and "as the firmware runs it" in l][0]
    assert "REFUSED/FULL/REFUSED" in nom and nom.endswith("storable: no")
    for br in ("high | 3 zones | sensor ON", "asrun | 3 zones | sensor ON"):
        l = [l for l in s.splitlines() if l.startswith(br) and "default level" in l and "as the firmware runs it" in l and "AUTOTUNE" in l][0]
        assert l.endswith("storable: on request")
    # the summariser applied to the raw log gives the same line
    o = open(os.path.join(d, "at_high_cton_default_relay.txt"), encoding="utf-8", errors="replace").read()
    assert rows.autotune_row(o).endswith("storable: on request")
    assert rows.autotune_row(o, True).endswith("storable: no (shadow what-if, not a firmware result)")
