#!/usr/bin/env python3
"""Standard rows on the round 4 ownerkiln plant (report only, docs/sim/OWNERKILN_MODEL.md).

    python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> --out DIR [--only low|nom|high|asrun] [--rows at3,at1,fire3,fire1,candle3,candle1]

Plant variant 3 = ownerkiln, the bracket by KILN_OWNERKILN_BRACKET (low | nom | high | asrun). The tube study and sim_realexec must be built with KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0
(so the build run is short). Rows, each run alone and in order, in the real firmware mode (REAL guard mode: the first guard event of the autotune ends the run):
  at3     all-zones autotune from cold on the wizard settings, cone 6 requested (KILN_TUBE_PART=ownerreal, KILN_OWNERREAL_VARIANTS=3, KILN_TUBE_REAL_STOP=1)
  at1     the same, the kiln as ONE control zone on the three-zone plant (KILN_ONEZONE=1 KILN_ONEZONE_3P=1)
  fire3   h10 cone 6 through the real profile executor (sim_realexec) with the nominal owner_real gains (docs/sim/data/g1slow_plants/R_0_22000.txt), because the autotune of the row stored none
  fire1   the same as one control zone (docs/sim/data/onezone/reh_v0.txt)
  candle3 / candle1  120 C candle hold of 1 h, then h10 cone 04 (candle_3z.txt / candle_1z.txt)
The cone error is in CONES (not C). Everything above the measured 598 C is extrapolated."""
import argparse, os, re, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
G3 = os.path.join(REPO, "docs", "sim", "data", "g1slow_plants", "R_0_22000.txt")
G1 = os.path.join(REPO, "docs", "sim", "data", "onezone", "reh_v0.txt")
C3 = os.path.join(HERE, "candle_3z.txt")
C1 = os.path.join(HERE, "candle_1z.txt")
# AUTOTUNE_AZ_FLAG_* (autotune_engine.h:694-724)
FLAGS = [(0x01, "CP_STOP"), (0x02, "CP_UNCONVERGED"), (0x04, "CP_NO_CURVE"), (0x08, "CLIMB_DONE"), (0x10, "CP_HEADROOM"), (0x20, "CP_ESTIMATE"), (0x40, "HR_FIRED"), (0x80, "TEST_STOP"),
         (0x100, "DWELL_DONE"), (0x200, "NOT_SOAKED"), (0x400, "MISMATCH"), (0x800, "DWELL_NONE"), (0x1000, "AUX_RESTART"), (0x2000, "HOLD_REFUSED"), (0x4000, "REACH_STOP"), (0x8000, "TRACE_FULL"),
         (0x10000, "RELAY_SKIPPED"), (0x20000, "RELAY_BLOCKED"), (0x40000, "RELAY_DONE"), (0x80000, "RELAY_SHORT"), (0x100000, "RELAY_LIMIT"), (0x200000, "RELAY_WINDOW"), (0x400000, "RELAY_TIME"),
         (0x800000, "T_TEST_BUDGET"), (0x1000000, "PINNED_LOW"), (0x2000000, "TC_DISCARD"), (0x4000000, "T_TEST_PLANNED")]
KINDS = {"0": "NONE", "1": "FULL", "2": "SKIPPED", "3": "QUICK", "4": "REFUSED"}  # AUTOTUNE_AZ_RES_* (autotune_engine.h:731-735); kind 4 is REFUSED by design, not a relay-measured result


def flag_names(v):
    return "|".join(n for b, n in FLAGS if v & b) or "none"


def hm(h):
    m = int(round(h * 60.0))
    return "%d h %02d min" % (m // 60, m % 60)


def run(exe, env, log):
    e = dict(os.environ)
    e.update(env)
    p = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=3600)
    open(log, "w").write(p.stdout)
    return p.stdout


def autotune_row(out):
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", out)
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+) flags (0x\w+)", out)
    first = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*)", out)
    gains = re.findall(r"Kp ([-\d.nae]+) Ti ([-\d.nae]+) s", out)
    if not m:
        return "no autotune line"
    return "%s, %s (%s h), T_test %s C, peak %s C, flags %s (%s), reason \"%s\"; guard trips: %s; results: %s; stored gains (Kp, Ti): %s" % (
        m.group(2), hm(float(m.group(5))), m.group(5), m.group(6), m.group(8), m.group(3), flag_names(int(m.group(3), 16)), m.group(9),
        ("%s guard %s zone %s at %s s (%s)" % (first.group(3), first.group(5)[:70], first.group(4), first.group(1), hm(float(first.group(2))))) if first else "none",
        "; ".join("%s=%s flags %s" % (x[1], KINDS.get(x[2], x[2]), flag_names(int(x[3], 16))) for x in k),
        ";".join("%s/%s" % g for g in gains if "nan" not in g[0]) or "none")


def firing_row(out):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    t = re.findall(r"TRIP [^\n]*? t=(\d+) s \(([\d.]+) h\) zone (\d) guard (\d+) \(([^)]*)\)", out)
    if not (m and r):
        return "no result (%s)" % (out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    trips = ", ".join("zone %s guard %s (%s) at %s" % (z, g, nm, hm(float(h))) for _, h, z, g, nm in t[:4]) or "none"
    return "%s, %s, cone error (cones) bottom/mid/top %s / %s / %s, peak true %s / %s / %s C, trips %s: %s" % (
        "finished" if m.group(5) == "1" else ("FAULTED and aborted" if m.group(6) == "1" else "ended unfinished"), hm(float(r.group(1))), r.group(2), r.group(3), r.group(4), r.group(5), r.group(6), r.group(7), r.group(8), trips)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default=None)
    ap.add_argument("--rows", default="at3,at1,fire3,fire1,candle3,candle1")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    rows = a.rows.split(",")
    lines = []
    for br in ("low", "nom", "high", "asrun"):
        if a.only and a.only != br:
            continue
        env = {"KILN_OWNERKILN_BRACKET": br}
        base = dict(env, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS="3", KILN_TUBE_REAL_STOP="1")
        rxb = dict(env, RX_PROF="15", RX_VARIANT="3", RX_MAX_H="48", RX_QUIET="1")
        jobs = [("at3", "AUTOTUNE 3 zones", tube, base, autotune_row), ("at1", "AUTOTUNE 1 zone ", tube, dict(base, KILN_ONEZONE="1", KILN_ONEZONE_3P="1"), autotune_row),
                ("fire3", "FIRING   3 zones", rx, dict(rxb, RX_FILE=G3), firing_row), ("fire1", "FIRING   1 zone ", rx, dict(rxb, RX_FILE=G1, RX_CTOT="22000", RX_ONEZONE="1", KILN_ONEZONE_3P="1"), firing_row),
                ("candle3", "CANDLE   3 zones", rx, dict(rxb, RX_FILE=C3, RX_PROF="0"), firing_row), ("candle1", "CANDLE   1 zone ", rx, dict(rxb, RX_FILE=C1, RX_PROF="0", RX_CTOT="22000", RX_ONEZONE="1", KILN_ONEZONE_3P="1"), firing_row)]
        for key, label, exe, e, fn in jobs:
            if key not in rows:
                continue
            o = run(exe, e, os.path.join(a.out, "%s_%s.txt" % (key, br)))
            lines.append("%-5s | %s | %s" % (br, label, fn(o)))
            print(lines[-1], flush=True)
    open(os.path.join(a.out, "rows_summary.txt"), "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
