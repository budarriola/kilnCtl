#!/usr/bin/env python3
"""Short repeat set on the third-generation plant (variant 5) and, for comparison, ownerkiln2 (variant 4) at the same settings. Host simulation only.
    python run3.py <dir with the built sim_tube_study.exe and sim_realexec.exe> <scratch dir> [--only fire|at]
Rows: (fire) h10 cone 6 and cone 10 firings through the real profile executor with the LOGTUNE2 'L' gains (data/logtune2/gains/L.txt, the settings worked out of the owner's log), kiln maximum 1355 C;
      (at)   the all-zones autotune from cold on the wizard settings at the stated cone 6 level (T_test 1222.2 C) and at the explicit 981 C level, sensor on, real guard mode, with the timeline
             (KILN_TUBE_TL) for the middle zone's dwell duty trend (last 60 min, percent per 2 h, as ATPLAN_SOAK_STUDY table 4)."""
import argparse, importlib.util, json, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ownerkiln_rows", os.path.join(HERE, "..", "ownerkiln_rows.py")); R = importlib.util.module_from_spec(spec); spec.loader.exec_module(R)
GAINS = os.path.join(HERE, "..", "..", "logtune2", "gains", "L.txt")
def sh(exe, env, timeout=7200):
    e = dict(os.environ); e.update(env)
    return subprocess.run([exe], capture_output=True, text=True, env=e, timeout=timeout).stdout
def fire(exe, work, variant, bracket, prof, name):
    lines = open(GAINS).read().splitlines(); keep = [l for l in lines if not l.startswith("RXPROF") or l.startswith("RXPROF %d " % prof)]
    f = os.path.join(work, "rx_%s.txt" % name); open(f, "w", newline="\n").write("\n".join(keep) + "\n")
    o = sh(exe, {"KILN_OWNERKILN_BRACKET": bracket, "RX_VARIANT": str(variant), "RX_MAX_H": "60", "RX_QUIET": "1", "RX_KILN_MAX": "1355", "RX_FILE": f, "RX_PROF": str(prof)})
    return dict(name=name, row=R.firing_row(o), out=o)
def at(exe, work, variant, bracket, ttest, name):
    env = {"KILN_OWNERKILN_BRACKET": bracket, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": str(variant), "KILN_TUBE_REAL_STOP": "1", "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": "1355",
           "KILN_TUBE_CT": "1", "KILN_ATHIGH_RELIEF": "1", "KILN_TUBE_TL": "1", "KILN_TUBE_TTEST": ttest}
    o = sh(exe, env)
    return dict(name=name, row=R.autotune_row(o), out=o, trend=trend(o))
def tl_rows(o):
    r = []
    for m in re.finditer(r"TL t=(\d+) ph (-?\d+) sp ([-\d.]+) \| rd ([-\d.]+) ([-\d.]+) ([-\d.]+) \| raw ([-\d.]+) ([-\d.]+) ([-\d.]+) \| duty ([-\d.]+) ([-\d.]+) ([-\d.]+)", o):
        r.append((int(m.group(1)), int(m.group(2)), [float(m.group(i)) for i in (10, 11, 12)]))
    return r
def trend(o, mins=(60, 90, 120, 150, 180, 210, 240)):
    rows = tl_rows(o); dw = [r for r in rows if r[1] == 4]
    if not dw: return None
    d0 = dw[0][0]; res = []
    for m in mins:
        t1 = d0 + m * 60; win = [r for r in dw if t1 - 3600 <= r[0] < t1]
        if len(win) < 100: res.append((m, None)); continue
        out = []
        for z in range(3):
            xs = [(r[0] - win[0][0]) / 3600.0 for r in win]; ys = [r[2][z] for r in win]; n = len(xs); mx = sum(xs) / n; my = sum(ys) / n
            sl = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs); out.append((round(my, 3), round(sl * 2 / my * 100, 1) if my > 0 else None))
        res.append((m, out))
    return dict(dwell_start_s=d0, trend=res)
if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("exe_dir"); ap.add_argument("work"); ap.add_argument("--only", default="")
    a = ap.parse_args(); os.makedirs(a.work, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe"); rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    jobs = []
    if a.only in ("", "fire"):
        for variant, br in ((5, "nom"), (5, "low"), (5, "high"), (4, "nom")):
            for prof, nm in ((15, "cone6"), (16, "cone10")):
                jobs.append(("fire", rx, variant, br, prof, "fire_%s_v%d_%s" % (nm, variant, br)))
    if a.only in ("", "at"):
        for variant, br in ((5, "nom"), (5, "low"), (5, "high"), (4, "nom")):
            for tt, nm in (("981", "expl981"), ("1222.2", "stated1222")):
                jobs.append(("at", tube, variant, br, tt, "at_%s_v%d_%s" % (nm, variant, br)))
    def go(j):
        kind, exe, variant, br, p, name = j
        d = fire(exe, a.work, variant, br, p, name) if kind == "fire" else at(exe, a.work, variant, br, p, name)
        open(os.path.join(a.work, name + ".out.txt"), "w", newline="\n").write(d.pop("out"))
        print(name, "|", d["row"], "|", json.dumps(d.get("trend")), flush=True); return d
    with ThreadPoolExecutor(4) as ex: res = list(ex.map(go, jobs))
    json.dump(res, open(os.path.join(a.work, "results3.json"), "w"), indent=1, default=str)
