#!/usr/bin/env python3
"""Standard rows on the ownerkiln plant (report only, docs/sim/OWNERKILN_MODEL.md), round 6a.

    python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> --out DIR --bracket low|nom|high|asrun
        [--ct on|off] [--rows at,fire] [--zones 3|1] [--tc bottom|mid|top]

--zones 1 (ONEZ-PLANT, docs/sim/OWNERKILN_MODEL.md "One-zone variant") runs the TRUE one-zone plant: one engine and executor zone, one relay duty on all three element groups, one thermocouple
(--tc, default mid), the three sections still simulated and reported. Its rows are --rows at,fire6,fire04 (see onezone_rows). Any other zone count is refused.

Plant variant 3 = ownerkiln, the bracket by KILN_OWNERKILN_BRACKET, THREE control zones (the one-zone variant of rounds 5 and 5b was a harness artefact and stays withdrawn; the true
one-zone plant of ONEZ-PLANT is --zones 1). The real firmware mode (REAL guard mode: the first guard event of the autotune ends the run). Kiln maximum 1355 C (the owner device's
max_temp_c; KILN_TUBE_KILNMAX / RX_KILN_MAX), so the default test level is 0.7 x 1355 = 948.5 C.
  at      all-zones autotune from cold on the wizard settings at the cone 6 level (t_test_c=1222.2, KILN_TUBE_TTEST) and at the default level (no t_test_c),
          KILN_TUBE_REAL_STOP=1. The computed result is printed as RXPLANT/RXZ lines (docs/sim/OWNERKILN_MODEL.md "Rows").
  fire    h10 cone 6 through the real profile executor (sim_realexec): (a) "gains computed" (relay autotune that gave every zone a finite Kp / Ti): the gains of the autotune of the SAME bracket and sensor setting that have a finite
          Kp / Ti for every zone (an RXZ line exists; the row line says whether today's firmware could save them: "storable" no / on request / automatic),
          cone 6 level first, then the default level; (b) "what-if, ATBOUND": the shadow dwell-only set (the same autotune with
          the relay step skipped, KILN_TUBE_NORELAY=1), which today's firmware computes but never uses and has no option to ask for. No foreign gains.
--ct on: the current-sensor path on every zone (autotune KILN_TUBE_CT=1 with KILN_ATHIGH_RELIEF=1, the guard 1 current relief the real executor always passes on
  the autotune heat-up; firing the executor default); off: a kiln without current sensors (autotune unset, firing RX_NOCT=1).
Result flags are decoded with the firmware's own tables (load_flag_tables parses them from the sources at run time, never a hand copy, and fails if a mask has no name).
The cone error is in CONES (not C). Everything above the measured 598 C is extrapolated."""
import argparse, os, re, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
CTL = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers")
G3 = os.path.join(REPO, "docs", "sim", "data", "g1slow_plants", "R_0_22000.txt")  # only its RXPROF lines (the h10 cone 6 profile) are used
KILN_MAX = "1355"  # the owner device max_temp_c (default test level 0.7 x 1355 = 948.5 C); the harness default is 1300
T_TEST_CONE6 = "1222.2"  # the stated level of the real run (zones page start body: t_test_c=1222.2 for cone 6)
KINDS = {"0": "NONE", "1": "FULL", "2": "SKIPPED", "3": "QUICK", "4": "REFUSED"}  # AUTOTUNE_AZ_RES_* (autotune_engine.h)


def _table(text, name):
    m = re.search(r"%s\[\]\s*=\s*\{(.*?)\n\};" % name, text, re.S)
    if not m:
        raise RuntimeError("firmware table %s not found" % name)
    return re.findall(r"\{(AUTOTUNE_AZ_\w+),\s*\"(\w+)\"\}", m.group(1))


def load_flag_tables(repo=REPO):
    """({mask: name} of the run flags, {mask: name} of the per-zone result flags), parsed from the firmware: the name tables of the autotune status JSON
    (drivers/http/dashboard_autotune_http.c k_az_flag_names / k_az_res_flag_names) and the masks of drivers/control/autotune_engine.h."""
    ctl = os.path.join(repo, "firmware", "KilnFW", "App", "drivers")
    h = open(os.path.join(ctl, "control", "autotune_engine.h"), encoding="utf-8", errors="replace").read()
    c = open(os.path.join(ctl, "http", "dashboard_autotune_http.c"), encoding="utf-8", errors="replace").read()
    defs = {n: int(v, 16) for n, v in re.findall(r"#define\s+(AUTOTUNE_AZ_(?:FLAG|RF)_\w+)\s+(0x[0-9A-Fa-f]+)u", h)}
    out = []
    for tab in ("k_az_flag_names", "k_az_res_flag_names"):
        d = {}
        for macro, nm in _table(c, tab):
            if macro not in defs:
                raise RuntimeError("%s names %s which autotune_engine.h does not define" % (tab, macro))
            d[defs[macro]] = nm
        out.append(d)
    for pre, tab, tn in (("AUTOTUNE_AZ_FLAG_", out[0], "k_az_flag_names"), ("AUTOTUNE_AZ_RF_", out[1], "k_az_res_flag_names")):
        miss = sorted(n for n, v in defs.items() if n.startswith(pre) and v not in tab)
        if miss:  # L2: fail loudly at run time, not only in the test
            raise RuntimeError("%s has no name for %s (autotune_engine.h defines them): the flags of a row would be decoded as unnamed" % (tn, ", ".join(miss)))
    return out[0], out[1], defs


AZ_FLAGS, RF_FLAGS, _DEFS = load_flag_tables()


def decode(v, table):
    names = [n for b, n in sorted(table.items()) if v & b]
    rest = v & ~sum(table)
    if rest:
        names.append("unnamed_0x%X" % rest)
    return "|".join(names) or "none"


def _macro_flags(text, name):
    """The AUTOTUNE_AZ_FLAG_* names OR-ed in a '#define name (...)' of autotune_engine.h (line continuations allowed)."""
    m = re.search(r"#define\s+%s\s+\(((?:[^()\n]|\\\n)*)\)" % name, text)
    if not m:
        raise RuntimeError("%s not found in autotune_engine.h" % name)
    return re.findall(r"AUTOTUNE_AZ_\w+", m.group(1))


def load_save_rule(repo=REPO):
    """Mirror of the firmware's save rule, parsed from the sources at run time: (block mask, request mask, DWELL_DONE, NOT_SOAKED, the result flags that make a zone
    unacceptable) from autotune_engine.h; the rule itself is autotune_az_flags_save_on_request / autotune_az_flags_accept_ok (autotune_engine.h) and
    autotune_az_result_acceptable_inl (autotune_az_result_ok.h), pinned by tests/test_ownerkiln_rows.py. NOT mirrored: the store bounds on K / tau / L / Kp / Ki
    (autotune_az_bounds_inl) and the all-zones tuned mask; a row says "automatic" or "on request" only for a set whose zones all pass the checks below."""
    ctl = os.path.join(repo, "firmware", "KilnFW", "App", "drivers", "control")
    h = open(os.path.join(ctl, "autotune_engine.h"), encoding="utf-8", errors="replace").read()
    defs = {n: int(v, 16) for n, v in re.findall(r"#define\s+(AUTOTUNE_AZ_\w+)\s+(0x[0-9A-Fa-f]+)u", h)}
    mask = lambda macro: sum(defs[n] for n in _macro_flags(h, macro))
    ok = open(os.path.join(ctl, "autotune_az_result_ok.h"), encoding="utf-8", errors="replace").read()
    bad = re.search(r"r->flags\s*&\s*\(([^)]*)\)", ok)
    if not bad:
        raise RuntimeError("autotune_az_result_ok.h: the unacceptable result flags were not found")
    return {"block": mask("AUTOTUNE_AZ_ACCEPT_BLOCK_FLAGS"), "request": mask("AUTOTUNE_AZ_ACCEPT_REQUEST_FLAGS"), "dwell_done": defs["AUTOTUNE_AZ_FLAG_DWELL_DONE"],
            "not_soaked": defs["AUTOTUNE_AZ_FLAG_NOT_SOAKED"], "bad_rf": sum(defs[n] for n in re.findall(r"AUTOTUNE_AZ_RF_\w+", bad.group(1)))}


SAVE_RULE = load_save_rule()


def storable_class(done, run_flags, zones, rule=None):
    """Whether today's firmware can save an autotune result, by the same rule as the firmware: "no", "on request" or "automatic".
    done = the engine state is DONE; run_flags = the run flag word; zones = [(kind, result flag word, kp, ti)] of the tuned zones (all three here).
    Saving is all or nothing: one zone that is not acceptable (kind not FULL / QUICK / SKIPPED, a result flag in bad_rf, no finite Kp and Ti) refuses the whole set
    (autotune_az_accept_commit pass 1). A run with a blocking run flag is saved on request only when every blocking flag is a request flag, the dwell was
    measured and the run is soaked (autotune_az_flags_save_on_request); with no blocking flag it is saved automatically."""
    r = rule or SAVE_RULE
    if not done or not zones:
        return "no"
    for kind, rf, kp, ti in zones:
        if kind not in (1, 2, 3) or (rf & r["bad_rf"]) or not (kp == kp and kp > 0 and ti == ti and ti > 0):
            return "no"
    blk = run_flags & r["block"]
    if blk == 0:
        return "automatic"
    if (blk & ~r["request"]) == 0 and (run_flags & r["dwell_done"]) and not (run_flags & r["not_soaked"]):
        return "on request"
    return "no"


def hm(h):
    m = int(round(h * 60.0))
    return "%d h %02d min" % (m // 60, m % 60)


def run(exe, env, log, keep):
    e = dict(os.environ)
    e.update(env)
    p = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=7200)
    open(log + ".full.tmp", "w", newline="\n").write(p.stdout)
    lines = p.stdout.splitlines()
    kept = [l for l in lines if re.match(keep, l)]
    open(log, "w", newline="\n").write("\n".join(kept[:400]) + "\n")
    os.remove(log + ".full.tmp")
    return p.stdout


AT_KEEP = r"(autotune:|\s+ONEZ_SECTIONS|RXORACLE |  result zone|  detail zone|  phases|  guard trips|  first responses|RXGAINS|RXPLANT|RXZ |  hold duty|\s+false trip|  autotune did not|ONEZ|  start estimate|\s+(ESP|PICO)|## owner_real|### variant|TRIP|guard )"
FIRE_KEEP = r"(ROW |RESULT |TRIP |PEAK_NODES|ONEZ_SECTIONS|FINSHORT|START REFUSED|RXPLANT|sim_realexec)"


def autotune_row(out, shadow=False, onez=False):
    """One text line of an autotune log. shadow = the relay-skipped what-if run (KILN_TUBE_NORELAY): its flags lack the RELAY_SKIPPED the firmware would set, so it is never classed as saveable."""
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", out)
    if not m:
        return "no autotune line"
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+) flags (0x\w+)", out)
    gains = re.findall(r"result zone \d \(\w+\): kind \d+ flags 0x\w+ K [^ ]+ C tau [^ ]+ s L [^ ]+ s \([^)]*\) Kp ([-\d.nae]+) Ti ([-\d.nae]+) s", out)
    first = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]", out)
    res = "; ".join("%s=%s [%s]" % ("the one zone" if onez else x[1], KINDS.get(x[2], x[2]), decode(int(x[3], 16), RF_FLAGS)) for x in k)
    g = ";".join("%s/%s" % q for q in gains if "nan" not in q[0] and float(q[0]) > 0) or "none"
    zl = [(int(x[2]), int(x[3], 16), float(q[0]), float(q[1])) for x, q in zip(k, gains)] if len(k) == len(gains) else []
    st = "no (shadow what-if, not a firmware result)" if shadow else storable_class(m.group(2).strip() == "DONE", int(m.group(3), 16), zl)
    return "%s, %s, T_test %s C, peak (hottest sensor) %s C, run flags %s [%s], reason \"%s\"; guard trip: %s; results: %s; gains computed Kp/Ti: %s; storable: %s" % (
        m.group(2), hm(float(m.group(5))), m.group(6), m.group(8), m.group(3), decode(int(m.group(3), 16), AZ_FLAGS), m.group(9),
        ("%s zone %s at %s (%s), true sensor node then %s C" % (first.group(3), first.group(4), hm(float(first.group(2))), first.group(5)[:90], first.group(6))) if first else "none", res, g, st)


def firing_row(out):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    t = re.findall(r"TRIP [^\n]*? t=(\d+) s \(([\d.]+) h\) zone (\d) guard (\d+) \(([^)]*)\)[^:\n]*: ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]\s*$", out, re.M)
    pk = re.search(r"internal mass \(the ware\) peaked at ([\d. ]+) C", out)
    if not (m and r):
        return "no result (%s)" % (out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    trips = "; ".join("zone %s guard %s (%s) at %s s = %s, true sensor node then %s C: %s" % (z, g, nm, s, hm(float(h)), tr, tx[:110]) for s, h, z, g, nm, tx, tr in t[:3]) or "none"
    return "%s, %s, cone error bottom/mid/top %s / %s / %s, peak sensor node %s / %s / %s C, peak ware %s C, trips %s: %s" % (
        "finished" if m.group(5) == "1" else ("FAULTED and aborted" if m.group(6) == "1" else "ended unfinished"), hm(float(r.group(1))), r.group(2), r.group(3), r.group(4),
        r.group(5), r.group(6), r.group(7), pk.group(1).strip().replace("  ", " ") if pk else "n/a", r.group(8), trips)




def _sections_fire(out):
    m = re.search(r"ONEZ_SECTIONS true face node bot/mid/top: cone_end ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) C; the one thermocouple is section (\d) \(0 bottom 1 mid 2 top\); executor zones (\d+), plant zone_count (\d+)", out)
    return m


def onez_firing_row(out):
    """One text line of a one-zone firing: end state, time, cone per true section (top / mid / bot) and at the thermocouple, trips with the guard name, abort reasons."""
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    s = _sections_fire(out)
    t = re.findall(r"TRIP [^\n]*? t=(\d+) s \(([\d.]+) h\) zone (\d) guard (\d+) \(([^)]*)\)[^:\n]*: ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]\s*$", out, re.M)
    refused = re.search(r"START REFUSED: ([^\n]*)", out)
    if refused:
        return "START REFUSED: %s" % refused.group(1)[:160]
    if not (m and r and s):
        return "no result (%s)" % (out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    fin = re.findall(r"FINSHORT [^\n]*", out)
    trips = "; ".join("guard %s (%s) at %s s = %s, true sections bot/mid/top then %s C: %s" % (g, nm, sec, hm(float(h)), tr, tx[:110]) for sec, h, z, g, nm, tx, tr in t[:3]) or "none"
    state = "finished" if m.group(5) == "1" else ("FAULTED and aborted" if m.group(6) == "1" else "ended unfinished")
    abort = "; ".join(f[:110] for f in fin) or ("fault abort (see the trip)" if m.group(6) == "1" else "none")
    return ("%s, %s (end of run %s), cone error at the thermocouple's true node %s | true sections top / mid / bot %s / %s / %s (peak true face node top / mid / bot %s / %s / %s C; the thermocouple is the %s section) | "
            "trips %s: %s | abort reason: %s | executor zones %s, plant zone_count %s") % (state, hm(float(r.group(1))), hm(float(m.group(4))), r.group(2), s.group(3), s.group(2), s.group(1), s.group(6), s.group(5), s.group(4),
                                                  ("bottom", "mid", "top")[int(s.group(7))], r.group(8), trips, abort, s.group(8), s.group(9))


def onezone_rows(a):
    """The ONEZ-PLANT rows for one bracket and one sensor setting: all-zones autotune at the cone 6 level and the default level (relay as the firmware runs it), then cone 6 and cone 04
    firings (h10 profiles 15 and 14) with the oracle gains and with the gains of the autotune result (the first set with finite gains, cone 6 level first)."""
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    br, ct = a.bracket, a.ct == "on"
    tag = "%s_ct%s_1z_%s" % (br, "on" if ct else "off", a.tc)
    label = "%s | 1 zone (thermocouple %s) | sensor %s | kiln max %s C" % (br, a.tc, "ON" if ct else "OFF", KILN_MAX)
    rows = ("at,fire6,fire04" if a.rows == "at,fire" else a.rows).split(",")
    one = {"KILN_ONEZONE": "1", "KILN_OWNERKILN_ONEZ_TC": a.tc}
    base = dict({"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": T_TEST_CONE6,
                 "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": KILN_MAX, "KILN_ORACLE_RXZ": "1"}, **one)
    if ct:
        base["KILN_TUBE_CT"] = "1"
        base["KILN_ATHIGH_RELIEF"] = "1"
    rxb = dict({"KILN_OWNERKILN_BRACKET": br, "RX_VARIANT": "3", "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": KILN_MAX, "RX_ONEZONE": "1"}, **one)
    if not ct:
        rxb["RX_NOCT"] = "1"
    lines = []
    ats = {}
    for level in ("cone6", "default"):
        env = dict(base)
        if level == "default":
            del env["KILN_TUBE_TTEST"]
        o = run(tube, env, os.path.join(a.out, "at_%s_%s_relay.txt" % (tag, level)), AT_KEEP)
        plant = re.search(r"^RXPLANT .*$", o, re.M)
        zl = re.findall(r"^RXZ .*$", o, re.M)
        gf = None
        if plant and zl:
            gf = os.path.join(a.out, "gains_%s_%s_relay.txt" % (tag, level))
            open(gf, "w", newline="\n").write(plant.group(0) + "\n" + "\n".join(zl) + "\n")
        orc = re.search(r"^RXORACLE 0 kp ([-+\d.eE]+|nan|-nan) ti ([-+\d.eE]+|nan|-nan) t_test ([-+\d.eE]+) Ku ([-+\d.eE]+|nan|-nan) Tu ([-+\d.eE]+|nan|-nan)", o, re.M)
        sec = re.search(r"ONEZ_SECTIONS autotune: true face peak bottom/mid/top ([\d.]+) ([\d.]+) ([\d.]+) C", o)
        k = re.search(r"RXGAINS \S+.*? kinds (\d+)/", o)
        lvl = "cone 6 level (1222.2 C)" if level == "cone6" else "default level (0.7 x %s = 948.5 C)" % KILN_MAX
        ats[level] = (gf, orc, lvl, k.group(1) if k else None)
        row = autotune_row(o, onez=True)
        orow = ("oracle Kp %s Ti %s s at T_test %s C (ultimate gain %s, period %s s)" % orc.groups()) if orc else "oracle: none"
        spread = ("true face peak bottom / mid / top %s / %s / %s C" % sec.groups()) if sec else "true section peaks n/a"
        if "at" in rows:
            lines.append("%s | AUTOTUNE %s, relay as the firmware runs it | %s | %s | %s" % (label, lvl, row, spread, orow))
            print(lines[-1], flush=True)
    prof = {}
    for nm, idx in (("fire6", 15), ("fire04", 14)):
        pl = [l for l in open(G3).read().splitlines() if l.startswith("RXPROF %d " % idx)]
        if len(pl) != 1:
            raise SystemExit("profile line %d not found in %s" % (idx, G3))
        prof[nm] = (idx, pl[0], "cone 6" if idx == 15 else "cone 04")
    auto = next(((v[0], v[2]) for v in (ats["cone6"], ats["default"]) if v[0]), None)
    orc = next(((v[1], v[2]) for v in (ats["cone6"], ats["default"]) if v[1] and "nan" not in v[1].group(1).lower() and float(v[1].group(1)) > 0), None)
    for nm in ("fire6", "fire04"):
        if nm not in rows:
            continue
        idx, pline, cone = prof[nm]
        for kind in ("oracle", "autotune"):
            if kind == "oracle" and orc is None:
                lines.append("%s | FIRING %s, oracle gains | NOT RUN: no oracle gains (the autotune of this bracket did not reach a measurable T_test)" % (label, cone))
            elif kind == "autotune" and auto is None:
                lines.append("%s | FIRING %s, gains of the autotune result | NOT RUN: no autotune of this bracket and sensor setting returned gains (cone 6 or default level)" % (label, cone))
            else:
                gf = os.path.join(a.out, "rxfile_%s_%s_%s.txt" % (nm, kind, tag))
                if kind == "oracle":
                    g, lvl = orc
                    kp, ti = float(g.group(1)), float(g.group(2))
                    body = ("RXPLANT variant 3 ctot 22000 ct %d maxramp 300\n"
                            "RXZ 0 kp %.9g ki %.9g kd 0 dtau 30 b 1 range 25 derive 1 ffon 0 k 0 tau 0 dead 0 fzon 0 fit_t 0 fit_a 19 lsrc 0 alpha 0 beta 0 tamb 19 tlo 0 thi 0\n" % (1 if ct else 0, kp, kp / ti))
                    src = "oracle gains (closed-loop oracle Kp %.4g Ti %.0f s at the T_test of the %s, PID only, no feed-forward model)" % (kp, ti, lvl)
                else:
                    g, lvl = auto
                    body = open(g).read()
                    src = "gains of the autotune result of the %s (relay result; whether today's firmware would save it is the AUTOTUNE row's storable field)" % lvl
                open(gf, "w", newline="\n").write(body + pline + "\n")
                o = run(rx, dict(rxb, RX_FILE=gf, RX_PROF=str(idx)), os.path.join(a.out, "fire_%s_%s_%s.txt" % (nm, kind, tag)), FIRE_KEEP)
                lines.append("%s | FIRING %s h10 | %s | %s" % (label, cone, src, onez_firing_row(o)))
            print(lines[-1], flush=True)
    with open(os.path.join(a.out, "rows_summary_1z.txt"), "a", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", required=True)
    ap.add_argument("--bracket", required=True, choices=["low", "nom", "high", "asrun"])
    ap.add_argument("--zones", default="3")
    ap.add_argument("--tc", default="mid", choices=["bottom", "mid", "top"])
    ap.add_argument("--ct", default="on", choices=["on", "off"])
    ap.add_argument("--rows", default="at,fire")
    a = ap.parse_args()
    if a.zones not in ("1", "3"):
        raise SystemExit("refused: ownerkiln has a valid three-zone mapping (--zones 3) and the true one-zone mapping (--zones 1: one engine zone, one executor zone, one relay on all three "
                         "element groups, one thermocouple; ONEZ-PLANT). Any other zone count has no valid mapping (the old 'one-zone' plant of rounds 5 and 5b kept three engine zones with a "
                         "duty-follow flag, a harness artefact, and stays withdrawn).")
    if a.zones == "3" and a.tc != "mid":
        raise SystemExit("refused: --tc only applies to the one-zone plant (--zones 1); the three-zone plant has one thermocouple per zone")
    os.makedirs(a.out, exist_ok=True)
    if a.zones == "1":
        return onezone_rows(a)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    br, ct = a.bracket, a.ct == "on"
    tag = "%s_ct%s" % (br, "on" if ct else "off")
    label = "%s | 3 zones | sensor %s | kiln max %s C" % (br, "ON" if ct else "OFF", KILN_MAX)
    rows = a.rows.split(",")
    base = {"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": T_TEST_CONE6,
            "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": KILN_MAX}
    if ct:  # the production autotune heat-up always passes guard 1 the current relief (guard3_ct_apply, profile_executor.c): the mirror needs KILN_ATHIGH_RELIEF=1 with the sensor on
        base["KILN_TUBE_CT"] = "1"
        base["KILN_ATHIGH_RELIEF"] = "1"
    rxb = {"KILN_OWNERKILN_BRACKET": br, "RX_VARIANT": "3", "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": KILN_MAX}
    if not ct:
        rxb["RX_NOCT"] = "1"
    lines = []

    def autotune(level, norelay):
        env = dict(base)
        if level == "default":
            del env["KILN_TUBE_TTEST"]
        if norelay:
            env["KILN_TUBE_NORELAY"] = "1"
        name = "%s_%s" % (level, "dwellonly" if norelay else "relay")
        o = run(tube, env, os.path.join(a.out, "at_%s_%s.txt" % (tag, name)), AT_KEEP)
        plant = re.search(r"^RXPLANT .*$", o, re.M)
        zl = re.findall(r"^RXZ .*$", o, re.M)
        gf = None
        if plant and zl:
            gf = os.path.join(a.out, "gains_%s_%s.txt" % (tag, name))
            open(gf, "w", newline="\n").write(plant.group(0) + "\n" + "\n".join(zl) + "\n")
        k = re.search(r"RXGAINS \S+.*? kinds (\d+)/(\d+)/(\d+)", o)
        kinds = "/".join(KINDS.get(x, x) for x in k.groups()) if k else "n/a"
        lvl = "cone 6 level (1222.2 C)" if level == "cone6" else "default level (0.7 x %s = 948.5 C)" % KILN_MAX
        return o, gf, kinds, lvl

    storable = None   # (text, gains file): the first relay autotune that computed gains for all three zones
    whatif = None
    if "at" in rows or "fire" in rows:
        for level in ("cone6", "default"):
            o, gf, kinds, lvl = autotune(level, False)
            row = autotune_row(o)
            lines.append("%s | AUTOTUNE %s, relay as the firmware runs it | result kinds returned %s | %s" % (label, lvl, kinds, row))
            print(lines[-1], flush=True)
            sc = re.search(r"storable: (no|on request|automatic)", row)
            if gf and storable is None:  # the firing takes the first set with gains; its label says whether today's firmware can save that set
                how = {"on request": "SAVEABLE ON REQUEST (the owner saves it, never automatic)", "automatic": "STORED AUTOMATICALLY"}.get(sc.group(1) if sc else "no",
                      "COMPUTED but NOT SAVEABLE by today's firmware (what-if)")
                storable = ("gains %s: the autotune at the %s, result kinds returned %s" % (how, lvl, kinds), gf)
        if "fire" in rows and storable is None:
            for level in ("cone6", "default"):
                o, gf, kinds, lvl = autotune(level, True)
                lines.append("%s | AUTOTUNE %s, relay step skipped = SHADOW dwell-only set (WHAT-IF ATBOUND: today's firmware computes it, never uses it and has no option to ask for it) | result kinds returned %s | %s" % (label, lvl, kinds, autotune_row(o, True)))
                print(lines[-1], flush=True)
                if gf and whatif is None:
                    whatif = ("gains WHAT-IF, ATBOUND: the shadow dwell-only set of the autotune at the %s, result kinds returned %s; today's firmware cannot save or use it" % (lvl, kinds), gf)
    if "fire" in rows:
        src = storable or whatif
        if src is None:
            lines.append("%s | FIRING cone 6 | NOT RUN: no autotune of this bracket and sensor setting returned gains (relay run or shadow dwell-only set, cone 6 or default level)" % label)
            print(lines[-1], flush=True)
        else:
            prof_lines = [l for l in open(G3).read().splitlines() if l.startswith("RXPROF 15 ")]
            if len(prof_lines) != 1:
                raise SystemExit("profile line 15 not found in %s" % G3)
            gf = os.path.join(a.out, "rxfile_fire_%s.txt" % tag)
            open(gf, "w", newline="\n").write(open(src[1]).read() + prof_lines[0] + "\n")
            o = run(rx, dict(rxb, RX_FILE=gf, RX_PROF="15"), os.path.join(a.out, "fire_%s.txt" % tag), FIRE_KEEP)
            lines.append("%s | FIRING cone 6 (%s) | %s" % (label, src[0], firing_row(o)))
            print(lines[-1], flush=True)
    with open(os.path.join(a.out, "rows_summary.txt"), "a", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
