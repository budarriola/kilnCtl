#!/usr/bin/env python3
"""AT_OWNERKILN3 runner: all-zones autotune on ownerkiln3 (variant 5) at many levels, then firings with the result's gains. Host simulation only.
usage: at3_run.py at   <exe_dir_stored> <out_dir> [--modes cold,L,vol] [--levels a,b] [--brackets nom,low,high] [--seeds 0,1,2] [--extra KEY=VAL;KEY=VAL] [--tag name]
       at3_run.py fire <exe_dir>        <out_dir> (reads <out_dir>/at_rows.jsonl)
The tube exe needs the scratch patch in at3_stored.patch.txt for the L / vol modes (KILN_AT3_STORED, KILN_AT3_VOL); cold runs need no patch.
Seeds of the autotune: 0 = nominal power, 1 = power x0.98, 2 = power x1.02 (KILN_TUBE_PWR, as ATDWELL2/ATPLAN). Firing variations 0,1,2 as LOGTUNE2 (RX_SEED, start C, mains walk)."""
import argparse, importlib.util, json, os, re, subprocess, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ownerkiln_rows", os.path.join(HERE, "..", "ownerkiln", "ownerkiln_rows.py")); R = importlib.util.module_from_spec(spec); spec.loader.exec_module(R)
GAINS_L = os.path.join(HERE, "..", "logtune2", "gains", "L.txt")
GAINS_B = os.path.join(HERE, "..", "logtune2", "gains", "B.txt")
LEVELS = {"default": None, "022": 586.1, "800": 800.0, "804": 804.0, "018": 715.0, "010": 902.8, "06": 997.8, "04": 1062.8, "1": 1137.2, "5": 1186.1, "6": 1222.2, "8": 1248.9, "10": 1285.0}
POWER_W = (3582.0, 3504.0, 3243.0)   # effective zone power at 20 C (OWNERKILN3_MODEL.md), energy = sum duty x power x 30 s
PH = {0: "RAMP", 1: "HOLD", 2: "CLIMB", 3: "SETTLE", 4: "DWELL", 5: "RELAY"}
TL = re.compile(r"TL t=(\d+) ph (-?\d+) sp ([-\d.]+) \| rd ([-\d.]+) ([-\d.]+) ([-\d.]+) \| raw ([-\d.]+) ([-\d.]+) ([-\d.]+) \| duty ([-\d.]+) ([-\d.]+) ([-\d.]+)")
def sh(exe, env, timeout=7200):
    e = dict(os.environ); e.update(env)
    return subprocess.run([exe], capture_output=True, text=True, env=e, timeout=timeout).stdout
def at_env(level, bracket, seed, mode, extra):
    env = {"KILN_OWNERKILN_BRACKET": bracket, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "5", "KILN_TUBE_REAL_STOP": "1", "KILN_G1AT_ATONLY": "1",
           "KILN_TUBE_KILNMAX": "1355", "KILN_TUBE_CT": "1", "KILN_ATHIGH_RELIEF": "1", "KILN_TUBE_TL": "1"}
    if LEVELS[level]: env["KILN_TUBE_TTEST"] = str(LEVELS[level])
    if seed == 1: env["KILN_TUBE_PWR"] = "0.98"
    if seed == 2: env["KILN_TUBE_PWR"] = "1.02"
    if mode == "L": env["KILN_AT3_STORED"] = os.path.abspath(GAINS_L)
    if mode == "vol": env["KILN_AT3_VOL"] = "1"
    env.update(extra or {})
    return env
def summarize(o):
    d = {}
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", o)
    if not m:
        refused = re.search(r"(?:START REFUSED|refused)[^\n]*", o)
        d["class"] = "not started"; d["reason"] = (refused.group(0)[:200] if refused else (o.strip().splitlines()[-1][:200] if o.strip() else "no output")); return d
    done = m.group(2).strip() == "DONE"; flags = int(m.group(3), 16)
    d.update(state=int(m.group(1)), done=done, flags=m.group(3), flag_names=R.decode(flags, R.AZ_FLAGS), hours=float(m.group(5)), t_test=float(m.group(6)), dwell_s=int(m.group(7)), peak=float(m.group(8)), reason=m.group(9))
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+) flags (0x\w+) K ([^ ]+) C tau ([^ ]+) s L ([^ ]+) s \(ff_l ([^,]+), l_meas ([^)]+)\) Kp ([-\d.nae]+) Ti ([-\d.nae]+) s", o)
    zl = []; zs = []
    for x in k:
        kp, ti = float(x[9]), float(x[10]); zl.append((int(x[2]), int(x[3], 16), kp, ti))
        zs.append(dict(zone=x[1], kind=R.KINDS.get(x[2], x[2]), rf=R.decode(int(x[3], 16), R.RF_FLAGS), K=float(x[4]), tau=float(x[5]), L=float(x[6]), ff_l=float(x[7]), Kp=kp, Ti=ti))
    d["zones"] = zs
    d["storable"] = R.storable_class(done, flags, zl)
    tr = re.search(r"guard trips during the autotune[^:]*: (\d+)", o); d["trips"] = int(tr.group(1)) if tr else None
    ft = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*)", o); d["first_trip"] = ft.group(0)[:200] if ft else None
    if d["storable"] != "no": d["class"] = "result" if d["storable"] == "automatic" else "saveable on request"
    elif d["trips"]: d["class"] = "tripped"
    elif done: d["class"] = "refused"
    else: d["class"] = "stopped"
    ph = re.search(r"phases:(.*?);", o); d["phase_marks"] = ph.group(1).strip() if ph else ""
    rows = [(int(g[0]), int(g[1]), [float(x) for x in g[3:6]], [float(x) for x in g[6:9]], [float(x) for x in g[9:12]]) for g in (mm.groups() for mm in TL.finditer(o))]
    if rows:
        tot = {}; kwh = 0.0
        for i, r in enumerate(rows):
            dt = (rows[i + 1][0] - r[0]) if i + 1 < len(rows) else 30
            tot[r[1]] = tot.get(r[1], 0) + dt
            kwh += sum(r[4][z] * POWER_W[z] for z in range(3)) * dt / 3.6e6
        d["phase_h"] = {PH.get(k2, str(k2)): round(v / 3600.0, 2) for k2, v in sorted(tot.items())}
        d["energy_kwh"] = round(kwh, 1)
        d["max_reading"] = round(max(max(r[2]) for r in rows), 1); d["max_raw"] = round(max(max(r[3]) for r in rows), 1)
        dw = [r for r in rows if r[1] == 4]
        d["dwell_start_s"] = dw[0][0] if dw else None
    gl = [l for l in o.splitlines() if l.startswith("RXZ ") or l.startswith("RXPLANT")]
    d["rxz"] = gl
    d["gains_ok"] = "RXGAINS ok" in o
    return d
def run_at(job):
    level, bracket, seed, mode, tag, exe, extra = job
    env = at_env(level, bracket, seed, mode, extra)
    o = sh(exe, env)
    d = summarize(o); d.update(level=level, bracket=bracket, seed=seed, mode=mode, tag=tag, key="%s|%s|%s|%d|%s" % (tag, mode, level, seed, bracket))
    return d, o
FIRE_VARS = {0: {}, 1: dict(RX_SEED="11", RX_START_C="18", RX_SUPPLY_AMP="0.01", RX_SUPPLY_SEED="1"), 2: dict(RX_SEED="12", RX_START_C="28", RX_SUPPLY_AMP="0.01", RX_SUPPLY_SEED="2")}
PROF = {"04": 14, "6": 15, "10": 16}
def gains_file(work, name, rxz_lines, profs=(14, 15, 16)):
    keep = [l for l in open(GAINS_L).read().splitlines() if l.startswith("RXPROF") and int(l.split()[1]) in profs]
    f = os.path.join(work, "rx_%s.txt" % name); open(f, "w", newline="\n").write("\n".join(rxz_lines + keep) + "\n"); return f
def run_fire(job):
    name, exe, gfile, cone, bracket, var, extra = job
    env = {"KILN_OWNERKILN_BRACKET": bracket, "RX_VARIANT": "5", "RX_MAX_H": "60", "RX_QUIET": "1", "RX_KILN_MAX": "1355", "RX_FILE": gfile, "RX_PROF": str(PROF[cone])}
    env.update(FIRE_VARS[var]); env.update(extra or {})
    o = sh(exe, env)
    d = dict(name=name, cl=cone, bracket=bracket, var=var)
    m = re.search(r"ROW .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", o)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS (\d+) (\d+) (\d+) trips (\d+)", o)
    if "START REFUSED" in o: d["refused"] = re.search(r"START REFUSED: ([^\n]*)", o).group(1)[:160]
    if m: d.update(total_h=float(m.group(2)), finished=int(m.group(3)), faulted=int(m.group(4)))
    if r: d.update(cone_err=[float(r.group(i)) for i in (2, 3, 4)], peakS=[int(r.group(i)) for i in (5, 6, 7)], trips=int(r.group(8)))
    d["trip_text"] = [t[:100] for t in re.findall(r"TRIP[^\n]*", o)[:2]]
    d["finshort"] = (re.search(r"FINSHORT ([^\n]*)", o).group(1)[:100] if "FINSHORT" in o else "")
    return d
if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("what"); ap.add_argument("exe_dir"); ap.add_argument("out")
    ap.add_argument("--modes", default="cold"); ap.add_argument("--levels", default=",".join(LEVELS)); ap.add_argument("--brackets", default="nom,low,high"); ap.add_argument("--seeds", default="0,1,2")
    ap.add_argument("--extra", default=""); ap.add_argument("--tag", default="base"); ap.add_argument("-j", type=int, default=8); ap.add_argument("--rows", default="at_rows.jsonl"); ap.add_argument("--fvar", type=int, default=-1, help="fire: use this firing variation for every result (default -1: the autotune seed)")
    a = ap.parse_args(); os.makedirs(a.out, exist_ok=True)
    extra = dict(kv.split("=", 1) for kv in a.extra.split(";") if kv)
    if a.what == "at":
        exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
        jobs = [(l, b, int(s), m, a.tag, exe, extra) for m in a.modes.split(",") for l in a.levels.split(",") for b in a.brackets.split(",") for s in a.seeds.split(",")]
        rf = os.path.join(a.out, a.rows)
        def go(j):
            d, o = run_at(j); open(os.path.join(a.out, "at_%s.txt" % re.sub(r"[^\w.-]", "_", d["key"])), "w", newline="\n").write("\n".join(l for l in o.splitlines() if not l.startswith("TL ")) + "\n")
            line = json.dumps(d); open(rf, "a", newline="\n").write(line + "\n")
            print(d["key"], d["class"], d.get("hours"), d.get("t_test"), d.get("reason", "")[:70], flush=True); return d
        with ThreadPoolExecutor(a.j) as ex: list(ex.map(go, jobs))
    elif a.what == "fire":
        exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
        rows = [json.loads(l) for l in open(os.path.join(a.out, a.rows))]
        jobs = []; fr = os.path.join(a.out, "fire%s_" % (("_v%d" % a.fvar) if a.fvar >= 0 else "") + a.rows)
        for d in rows:
            if d.get("class") in ("result", "saveable on request") and d.get("gains_ok"):
                g = gains_file(a.out, re.sub(r"[^\w.-]", "_", d["key"]), d["rxz"])
                for c in ("04", "6", "10"): jobs.append((d["key"], exe, g, c, d["bracket"], d["seed"] if a.fvar < 0 else a.fvar, extra))
        for nm, gp in ((("setL", GAINS_L), ("benchB", GAINS_B)) if a.fvar < 0 else ()):
            for b in a.brackets.split(","):
                for v in (0, 1, 2):
                    for c in ("04", "6", "10"): jobs.append((nm, exe, os.path.abspath(gp), c, b, v, extra))
        def gof(j):
            d = run_fire(j); open(fr, "a", newline="\n").write(json.dumps(d) + "\n"); print(d["name"], d["cl"], d["bracket"], d.get("finished"), d.get("cone_err"), flush=True); return d
        with ThreadPoolExecutor(a.j) as ex: list(ex.map(gof, jobs))
