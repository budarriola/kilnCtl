#!/usr/bin/env python
"""atswing: per-row relay trace (needs a sim_tube_study built with docs/sim/data/athigh/atswing_trace.patch.txt applied: ATSW_TRACE prints).
usage: atswing_trace.py <sim_tube_study.exe> <out_dir> <variant 0|1|2> <ctot> <top stock|1.0|0.7> <T> [more T ...]
Prints per row: rl_h, bar, uhold, the levels, d/dmax, the duty split (mean time hi vs lo per cycle), swing per 15 min window, the end reason."""
import os, re, subprocess, sys, tempfile, shutil
EXE, OUT, V, CT, TOP = sys.argv[1:6]
TS = [int(x) for x in sys.argv[6:]]
os.makedirs(OUT, exist_ok=True)
for T in TS:
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=V, KILN_TUBE_TTEST=str(T), KILN_TUBE_CTOT=CT, KILN_G1AT_ATONLY="1", ATSW_TRACE="1")
    env.pop("KILN_G1AT_TOPRATIO", None)
    if TOP != "stock": env["KILN_G1AT_TOPRATIO"] = TOP
    if os.environ.get("ATSW_NOCT") is None: env["KILN_TUBE_CT"] = "1"
    cwd = tempfile.mkdtemp(prefix="atsw_")
    try:
        p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    name = "v%s_c%s_top%s_T%d" % (V, CT, TOP, T)
    open(os.path.join(OUT, name + ".txt"), "w").write(t)
    lines = [l for l in t.splitlines() if l.startswith("ATSW ")]
    flips = [l for l in lines if " flip " in l]
    edges = [l for l in lines if " edge " in l]
    wins = [l for l in lines if "swingwin" in l]
    def f(l, k): return float(re.search(r"\b%s (\S+)" % k, l).group(1))
    print("=== %s: %d flips, %d edges, %d swing windows" % (name, len(flips), len(edges), len(wins)))
    if flips:
        l0 = flips[0]
        print("  h %.2f uhold %.3f levels hi/lo z0 %.3f/%.3f z1 %.3f/%.3f z2 %.3f/%.3f dmax %.3f (first flip)" % (f(l0, "h"), f(l0, "uhold"), f(l0, "hi0"), f(l0, "lo0"), f(l0, "hi1"), f(l0, "lo1"), f(l0, "hi2"), f(l0, "lo2"), f(l0, "dmax")))
        # on (hi) and off (lo) durations from flips
        tm = [(int(re.search(r"rl_s (\d+)", l).group(1)), "lo->hi" in l) for l in flips]
        on = [tm[i + 1][0] - tm[i][0] for i in range(len(tm) - 1) if tm[i][1]]
        off = [tm[i + 1][0] - tm[i][0] for i in range(len(tm) - 1) if not tm[i][1]]
        print("  hi-level time per cycle mean %.0f s (n=%d); lo-level time mean %.0f s (n=%d)" % (sum(on) / max(1, len(on)), len(on), sum(off) / max(1, len(off)), len(off)))
    if edges:
        print("  d/dmax/a per cycle edge: " + "; ".join("d%.3f/m%.3f/a%.2f" % (f(l, "d"), f(l, "dmax"), f(l, "a")) for l in edges[:8]))
    if wins:
        sw = [(f(l, "swing"), f(l, "bar")) for l in wins]
        print("  15-min windows: n=%d swing min %.2f mean %.2f max %.2f; bar %.2f; windows under bar: %d" % (len(sw), min(a for a, b in sw), sum(a for a, b in sw) / len(sw), max(a for a, b in sw), sw[-1][1], sum(1 for a, b in sw if a < b)))
    m = re.search(r"^autotune: state \d+ \((.*?)\) flags 0x\w+, ended at \d+ s \(([\d.]+) h\), T_test (\S+) C.*reason \"(.*)\"", t, re.M)
    print("  end:", m.groups() if m else "?")
