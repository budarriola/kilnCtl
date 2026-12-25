#!/usr/bin/env python3
"""Standard rows on the ownerkiln plant (report only, docs/sim/OWNERKILN_MODEL.md).

    python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> [--out DIR]

Rows (plant variant 3 = ownerkiln; KILN_OWNERKILN_HILOSS=0.7 / 1.3 scales the K-23 conductivity growth above 600 C, KILN_OWNERKILN_DRY=1 turns the moisture sink off):
  autotune   all-zones autotune on the wizard settings (cone 6 = T_test of 1222.2 C requested), 3 zones and the whole kiln as one zone
  firing     h10 cone 6 (150 C/h to 1112.8, 60 C/h to 1212.8, 10 min hold) through the REAL profile executor (sim_realexec),
             gains of the nominal owner_real plant's autotune (the ownerkiln autotune may not finish; docs/sim/data/g1slow_plants/R_0_22000.txt, one-zone gains
             docs/sim/data/onezone/reh_v0.txt), 3 zones and one zone
The numbers come from a model extrapolated far above the measured range (the log stops near 460 C).
"""
import argparse, os, re, subprocess, sys

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
G3 = os.path.join(REPO, "docs", "sim", "data", "g1slow_plants", "R_0_22000.txt")
G1 = os.path.join(REPO, "docs", "sim", "data", "onezone", "reh_v0.txt")


def run(exe, env, log):
    e = dict(os.environ)
    e.update(env)
    p = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=3000)
    open(log, "w").write(p.stdout)
    return p.stdout


def autotune_row(out, label):
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", out)
    trips = re.search(r"guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)", out)
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+)", out)
    if not m:
        return "%s: no autotune line" % label
    return "%s: %s, %.2f h (limit 16 h), T_test %s C, peak %s C, trips %s, result kinds %s, reason \"%s\"" % (label, m.group(2), float(m.group(5)), m.group(6), m.group(8), trips.group(1) if trips else "?", ",".join(x[2] for x in k), m.group(9))


def firing_row(out, label):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    t = re.findall(r"Pico S\d+[^\n]*|TRIP[^\n]*|FAULT[^\n]*", out)
    if not (m and r):
        return "%s: no result (%s)" % (label, out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    return "%s: finished %s faulted %s, %.2f h, cone error bottom/mid/top %s / %s / %s, peak S %s / %s / %s C, trips %s %s" % (label, m.group(5), m.group(6), float(r.group(1)), r.group(2), r.group(3), r.group(4), r.group(5), r.group(6), r.group(7), r.group(8), ("; " + t[0][:120]) if t else "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", default=r"C:\wt\kilnmodel_out\rows")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    lines = []
    # round 2: the plant is the nominal one (K-23 conductivity law) and the two brackets that scale its growth above 600 C by 0.7 and 1.3; the moisture sink is off (a dried-out kiln)
    for tag, hi in (("nominal", None), ("low0.7", "0.7"), ("high1.3", "1.3")):
        env = {"KILN_OWNERKILN_DRY": "1"}
        if hi:
            env["KILN_OWNERKILN_HILOSS"] = hi
        name = "plant %s" % tag
        o = run(tube, dict(env, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS="3"), os.path.join(a.out, "at3_%s.txt" % tag))
        lines.append("AUTOTUNE 3 zones, " + autotune_row(o, name))
        o = run(tube, dict(env, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS="3", KILN_ONEZONE="1"), os.path.join(a.out, "at1_%s.txt" % tag))
        lines.append("AUTOTUNE 1 zone , " + autotune_row(o, name))
        o = run(rx, dict(env, RX_FILE=G3, RX_PROF="15", RX_VARIANT="3", RX_MAX_H="48", RX_QUIET="1"), os.path.join(a.out, "fire3_%s.txt" % tag))
        lines.append("FIRING   3 zones, " + firing_row(o, name))
        o = run(rx, dict(env, RX_FILE=G1, RX_PROF="15", RX_VARIANT="3", RX_CTOT="22000", RX_ONEZONE="1", RX_MAX_H="48", RX_QUIET="1"), os.path.join(a.out, "fire1_%s.txt" % tag))
        lines.append("FIRING   1 zone , " + firing_row(o, name))
    print("\n".join(lines))
    open(os.path.join(a.out, "rows_summary.txt"), "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
