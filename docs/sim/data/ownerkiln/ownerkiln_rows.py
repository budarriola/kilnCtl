#!/usr/bin/env python3
"""Standard rows on the ownerkiln plant (report only, docs/sim/OWNERKILN_MODEL.md).

    python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> --out DIR [--only wet|dry|nominal|low|high]

Plant variant 3 = ownerkiln. Brackets: low = conductivity growth above 598 C x0.7 (KILN_OWNERKILN_HILOSS) with the lid / peephole term x0.5 (KILN_OWNERKILN_LIDLOSS),
high = x1.3 and x2, nominal = neither. KILN_OWNERKILN_DRY=1 = no water in the brick. Each in wet and dry.
Rows (the tube study and sim_realexec are built with KILN_TUBE_PART=ownerfit KILN_OWNERFIT_ITERS=0 so the build run is short):
  autotune   all-zones autotune on the wizard settings, cone 6 (T_test 1222.2 C requested), REAL guard mode (KILN_TUBE_REAL_STOP=1: the first guard event ends the run),
             3 zones, and the ONE-zone kiln on the SAME three-zone plant (KILN_ONEZONE=1 KILN_ONEZONE_3P=1: one duty drives all three elements, the control zone reads the middle thermocouple)
  firing     h10 cone 6 through the REAL profile executor (sim_realexec), 3 zones and one zone (RX_ONEZONE=1 KILN_ONEZONE_3P=1), with the nominal owner_real autotune gains
             (docs/sim/data/g1slow_plants/R_0_22000.txt, one zone docs/sim/data/onezone/reh_v0.txt) unless the plant's own autotune stored gains (stated per row)
The cone error is in CONES (not C). Everything above the measured 598 C is extrapolated.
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
    names = {"0": "NONE", "1": "FULL", "2": "SKIPPED", "3": "QUICK", "4": "REFUSED"}  # AUTOTUNE_AZ_RES_* (autotune_engine.h:731-735); kind 4 is REFUSED, not a relay-measured result
    first = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*)", out)
    gains = re.findall(r"Kp ([-\d.nae]+) Ti ([-\d.nae]+) s", out)
    if not m:
        return "%s: no autotune line" % label
    return "%s: %s, %.2f h (%s), first stopping event %s, T_test %s C, peak %s C, result kinds %s, stored gains (Kp, Ti) %s" % (label, m.group(2), float(m.group(5)), hm(float(m.group(5))),
        ("%s guard %s zone %s at %s s (%s)" % (first.group(3), first.group(5)[:60], first.group(4), first.group(1), hm(float(first.group(2))))) if first else "none", m.group(6), m.group(8),
        ",".join("%s=%s" % (x[0], names.get(x[2], x[2])) for x in k), ";".join("%s/%s" % g for g in gains) or "none")


def hm(h):
    m = int(round(h * 60.0))
    return "%d h %02d min" % (m // 60, m % 60)


def firing_row(out, label):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    t = re.findall(r"Pico S\d+[^\n]*|TRIP[^\n]*|FAULT[^\n]*", out)
    if not (m and r):
        return "%s: no result (%s)" % (label, out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    return "%s: finished %s faulted %s, %s, cone error (cones) bottom/mid/top %s / %s / %s, peak S %s / %s / %s C, trips %s %s" % (label, m.group(5), m.group(6), hm(float(r.group(1))), r.group(2), r.group(3), r.group(4), r.group(5), r.group(6), r.group(7), r.group(8), ("; " + t[0][:120]) if t else "")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", required=True)
    ap.add_argument("--only", default=None)
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    lines = []
    kinds = {"nominal": {}, "low": {"KILN_OWNERKILN_HILOSS": "0.7", "KILN_OWNERKILN_LIDLOSS": "0.5"}, "high": {"KILN_OWNERKILN_HILOSS": "1.3", "KILN_OWNERKILN_LIDLOSS": "2"}}
    for wet in (True, False):
        for tag, br in kinds.items():
            name = "%s %s" % ("wet" if wet else "dry", tag)
            if a.only and a.only not in name:
                continue
            env = dict(br)
            if not wet:
                env["KILN_OWNERKILN_DRY"] = "1"
            fn = name.replace(" ", "_")
            base = dict(env, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS="3", KILN_TUBE_REAL_STOP="1")
            o = run(tube, base, os.path.join(a.out, "at3_%s.txt" % fn))
            lines.append("AUTOTUNE 3 zones, " + autotune_row(o, name))
            o = run(tube, dict(base, KILN_ONEZONE="1", KILN_ONEZONE_3P="1"), os.path.join(a.out, "at1_%s.txt" % fn))
            lines.append("AUTOTUNE 1 zone , " + autotune_row(o, name))
            o = run(rx, dict(env, RX_FILE=G3, RX_PROF="15", RX_VARIANT="3", RX_MAX_H="48", RX_QUIET="1"), os.path.join(a.out, "fire3_%s.txt" % fn))
            lines.append("FIRING   3 zones, " + firing_row(o, name))
            o = run(rx, dict(env, RX_FILE=G1, RX_PROF="15", RX_VARIANT="3", RX_CTOT="22000", RX_ONEZONE="1", KILN_ONEZONE_3P="1", RX_MAX_H="48", RX_QUIET="1"), os.path.join(a.out, "fire1_%s.txt" % fn))
            lines.append("FIRING   1 zone , " + firing_row(o, name))
    print("\n".join(lines))
    open(os.path.join(a.out, "rows_summary.txt"), "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
