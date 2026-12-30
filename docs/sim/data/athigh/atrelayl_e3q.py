#!/usr/bin/env python
"""ATRELAYL: run sim_autotune_e3q (the sim_at_e3q executable) one preset per process for one candidate, and tabulate.
usage: atrelayl_e3q.py run <exe> <outdir> <variant-name> <KILN_ATRELAYL value or ''>     (4 parallel processes, skips finished presets)
       atrelayl_e3q.py table <outdir-parent> base a b c1 c2
The scratch switch KILN_ATRELAYL lives in the scratch patch (atrelayl_scratch.patch.txt); an empty value is the unpatched behaviour."""
import os, re, subprocess, sys, tempfile, shutil
from concurrent.futures import ThreadPoolExecutor
PRESETS = "big_uncoupled big_uneven_power70 big_top_loss_x1p5 big_dead_time_x2 big_underpowered_top big_coupling_strong big_coupling_vstrong asym_unc_power70 asym_unc_toploss size_20min_1z small_tau15 small_tau15_b20 small_tau30_b50 small_tau30_pwr0p7 small_tau30_pwr1p5 small_tau60_pwr0p7 small_tau60_pwr1p5 size_90min_3z size_3h_3z size_3h_3z_b20 size_3h_3z_pwr0p7 size_6h_3z hold_0p86 hold_1p10 hold_1p20 hold_1p10_6h".split()

def run_one(a):
    exe, out, mode, p = a
    f = os.path.join(out, p + ".txt")
    if os.path.exists(f) and os.path.getsize(f) > 0 and "E3q" in open(f, errors="replace").read()[-4000:] + "E3q": pass
    if os.path.exists(f + ".done"): return p
    env = dict(os.environ, KILN_E3Q_ONLY=p)
    env.pop("KILN_ATRELAYL", None)
    if mode: env["KILN_ATRELAYL"] = mode
    cwd = tempfile.mkdtemp(prefix="e3q_")
    try:
        r = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3400)
    finally:
        shutil.rmtree(cwd, ignore_errors=True)
    open(f, "w").write(r.stdout + r.stderr)
    open(f + ".done", "w").write(str(r.returncode))
    return p

def parse(path):
    out = {}
    t = open(path, errors="replace").read()
    for ln in t.splitlines():
        m = re.search(r"E3Q E3y (\S+)\s+(@norelay|@fitfail)? ?M1 \| ORACLE", ln)
        if not m: continue
        g = lambda rx: (re.search(rx, ln) or [None, "nan", "nan", "nan"])
        o = re.search(r"over ([-\d.]+)\|([-\d.]+) worst-seed excess ([-\d.]+) \(worst M1 ([-\d.]+)\)", ln)
        u = re.search(r"; under ([-\d.]+)\|([-\d.]+) \(excess ([-\d.]+)\)", ln)
        st = re.search(r"settle (-?\d+)\|(-?\d+) s \(excess (-?\d+)\)", ln)
        mh = re.search(r"signed mean hi ([+-][\d.]+)\|([+-][\d.]+) lo ([+-][\d.]+)\|([+-][\d.]+); RMS ([\d.]+)\|([\d.]+); p2p ([\d.]+)\|([\d.]+)", ln)
        rw = re.search(r"raw entry ([-\d.]+)\|([-\d.]+) \(excess ([-\d.]+), worst abs ([-\d.]+)\)", ln)
        ch = re.search(r"cone hi ([+-][\d.]+)\|([+-][\d.]+) \(excess ([+-][\d.]+)\)", ln)
        if not (o and st and mh): continue
        out[(m.group(1), m.group(2) or "relay")] = dict(over_m1=o.group(1), over_orc=o.group(2), over_excess=o.group(3), worst_m1=o.group(4), under_excess=u.group(3) if u else "nan",
            settle_m1=st.group(1), settle_orc=st.group(2), settle_excess=st.group(3), mean_hi_m1=mh.group(1), mean_hi_orc=mh.group(2), mean_lo_m1=mh.group(3), mean_lo_orc=mh.group(4), rms_m1=mh.group(5), rms_orc=mh.group(6), p2p_m1=mh.group(7), p2p_orc=mh.group(8), cone_over_excess=ch.group(3) if ch else "nan", raw_excess=rw.group(3) if rw else "nan")
    sv = re.findall(r"E3Q relay-off saveable on request, preset (\S+)\s+(\d+) runs: excess hold overshoot M1 - ORACLE mean ([+-][\d.]+) C, worst ([+-][\d.]+) C", t)
    trips = re.findall(r"E3Q guards (\S+?)(@\w+)?\s+(\S+): closed loop M1 (\d+) / ORACLE (\d+) of (\d+) seeds", t)
    return out, sv, trips, t

if __name__ == "__main__":
    if sys.argv[1] == "run":
        exe, outp, name, mode = sys.argv[2:6]
        out = os.path.join(outp, name); os.makedirs(out, exist_ok=True)
        with ThreadPoolExecutor(4) as ex:
            for p in ex.map(run_one, [(exe, out, mode, p) for p in PRESETS]): print("done", name, p, flush=True)
    elif sys.argv[1] == "worse":
        parent = sys.argv[2]; vs = sys.argv[3:]
        print("rows where a candidate is worse than base by more than 0.5 C on over_excess, under_excess, raw entry excess or worst M1 overshoot (mean over 5 seeds, per preset and pass), or by more than 0.35 cone on cone_over_excess")
        for v in vs:
            if v == "base": continue
            for tag in ("@norelay", "@fitfail"):
                for p in PRESETS:
                    fb, fv = os.path.join(parent, "base", p + ".txt"), os.path.join(parent, v, p + ".txt")
                    if not (os.path.exists(fb) and os.path.exists(fv)): continue
                    b = parse(fb)[0].get((p, tag)); x = parse(fv)[0].get((p, tag))
                    if not (b and x): continue
                    for k, lim in (("over_excess", 0.5), ("under_excess", 0.5), ("raw_excess", 0.5), ("worst_m1", 0.5), ("cone_over_excess", 0.35)):
                        try: dlt = float(x[k]) - float(b[k])
                        except Exception: continue
                        if dlt > lim: print("%s %s %s %s: base %s -> %s (+%.2f)" % (v, tag, p, k, b[k], x[k], dlt))
    elif sys.argv[1] == "stress":
        parent = sys.argv[2]; vs = sys.argv[3:]
        print("relay-off stress pass (dwell-only gains, saveable on request runs): pooled excess hold overshoot M1 - ORACLE per candidate; presets counted once (KILN_E3Q_ONLY matches by substring, so a file also holds longer-named presets; only the preset the file is named for is read)")
        for v in vs:
            N = 0; S = 0.0; W = -9.0; rows = []
            for p in PRESETS:
                f = os.path.join(parent, v, p + ".txt")
                if not os.path.exists(f): continue
                o, sv, trips, t = parse(f)
                for (name, n, mean, worst) in sv:
                    if name != p: continue
                    N += int(n); S += int(n) * float(mean); W = max(W, float(worst)); rows.append("%s %s %s %s" % (name, n, mean, worst))
            print("%s: %d saveable runs, pooled excess %+.2f C, worst preset-worst %+.2f C" % (v, N, S / max(N, 1), W))
            print("   " + "; ".join(rows))
    else:
        parent = sys.argv[2]; vs = sys.argv[3:]
        print("E3y metrics (mean over 5 seeds, M1 gains | ORACLE): settle excess s, mean hi (signed mean over the hold), rms; pass @norelay = dwell-only gains (report only), @fitfail = fit-failed gains (gated); trips = firings that tripped (M1)")
        for tag in ("@norelay", "@fitfail"):
            print("\n### pass", tag)
            print("preset | " + " | ".join("%s: over_exc C, under_exc C, settle_exc s, mean_hi C, rms_exc C, cone_over_exc, M1 guard trips" % v for v in vs))
            for p in PRESETS:
                cells = []
                for v in vs:
                    f = os.path.join(parent, v, p + ".txt")
                    if not os.path.exists(f): cells.append("-"); continue
                    o, sv, trips, t = parse(f)
                    d = o.get((p, tag))
                    nt = "+".join("%s %s" % (x[2], x[3]) for x in trips if (x[1] or "relay") == tag and x[0] == p and int(x[3]) > 0) or "0"
                    cells.append("%s, %s, %s, %s, %.2f, %s, %s" % (d["over_excess"], d["under_excess"], d["settle_excess"], d["mean_hi_m1"], float(d["rms_m1"]) - float(d["rms_orc"]), d["cone_over_excess"], nt) if d else "n/a")
                print(p + " | " + " | ".join(cells))
