#!/usr/bin/env python3
"""ATDWELL2 runner: autotune (both levels) + h10 firings at cone 04 / 6 / 10 for one candidate, brackets and noise seeds.
usage: run5.py CAND BRACKETS SEEDS OUTDIR [zones]   (CAND names are in CANDS; BRACKETS e.g. nom,low,high,asrun; SEEDS e.g. 0,1,2,3,4,5; seed 0 = no variation)
Variation per seed (default off, seed 0): start temperature offset uniform 0..3 C (KILN_ATD_T0OFF), mains +/-1 % = power +/-2 % uniform (KILN_TUBE_PWR for the autotune,
RX_PWR_X for the firings), reading noise draw (KILN_ATD_SEED) on top of the harness's 0.3 C reading noise."""
import os, re, sys, subprocess, csv, random
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
BUILD = os.environ.get("ATD_BUILD", "C:/wt/atdwell2_scratch/build")
OK = os.environ.get("ATD_OK", "C:/wt/atdwell2_scratch/src/docs/sim/data/ownerkiln/ownerkiln_rows.py")
G3 = "C:/wt/atdwell2_scratch/src/docs/sim/data/g1slow_plants/R_0_22000.txt"
RX = BUILD + "/kilnctl_host_tests_sim_realexec.exe"
prof = {l.split()[1]: l for l in open(G3).read().splitlines() if l.startswith("RXPROF ")}
CANDS = {"C0": {}, "REF240": {"KILN_ATD_MIN": "240"}, "Bt": {"KILN_ATD2_B": "45"},
         "A120_60": {"KILN_ATD2_D": "120", "KILN_ATD2_W": "60"}, "A120_90": {"KILN_ATD2_D": "120", "KILN_ATD2_W": "90"},
         "A150_60": {"KILN_ATD2_D": "150", "KILN_ATD2_W": "60"}, "A150_90": {"KILN_ATD2_D": "150", "KILN_ATD2_W": "90"},
         "B30": {"KILN_ATD2_B": "30"}, "B45": {"KILN_ATD2_B": "45"},
         "C_120_60_B45": {"KILN_ATD2_D": "120", "KILN_ATD2_W": "60", "KILN_ATD2_B": "45"}}
def draw(seed):
    if seed == 0: return {}, {}
    r = random.Random(1000 + seed); t0 = r.uniform(0, 3); pw = 1 + r.uniform(-0.02, 0.02)
    return ({"KILN_ATD_SEED": str(seed), "KILN_ATD_T0OFF": "%.3f" % t0, "KILN_TUBE_PWR": "%.4f" % pw}, {"RX_PWR_X": "%.4f" % pw})
def parse_at(t):
    r = {}
    m = re.search(r"autotune: state \d+ \((.*?)\) flags 0x(\w+), ended at \d+ s \(([\d.]+) h\), T_test (\S+) C, dwell (\d+) s, peak \S+ C, reason \"(.*?)\"", t)
    if not m: return None
    r.update(state=m.group(1), flags=m.group(2), end_h=float(m.group(3)), dwell_min=int(m.group(5)) / 60.0, reason=m.group(6)[:70])
    for z in range(3):
        m = re.search(r"result zone %d \([^)]*\): kind (\d+) flags 0x(\w+) K (\S+) C tau (\S+) s L (\S+) s .*?Kp (\S+) Ti (\S+) s" % z, t)
        if m: r.update({f"kind{z}": m.group(1), f"K{z}": m.group(3), f"tau{z}": m.group(4), f"L{z}": m.group(5), f"Kp{z}": m.group(6), f"Ti{z}": m.group(7)})
    m = re.search(r"guard trips during the autotune.*?: (\d+)", t); r["at_trips"] = m.group(1) if m else ""
    return r
def fire(gains, br, cp, rxenv, tag):
    gf = gains + f".p{cp}.rx"
    open(gf, "w", newline="\n").write(open(gains).read() + prof[cp] + "\n")
    env = dict(os.environ, KILN_OWNERKILN_BRACKET=br, RX_VARIANT="3", RX_MAX_H="48", RX_QUIET="1", RX_KILN_MAX="1355", RX_FILE=gf, RX_PROF=cp, **rxenv)
    p = subprocess.run([RX], env=env, capture_output=True, text=True, timeout=7200)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS .*? trips (\d+)", p.stdout)
    return r.groups() if r else None
def job(a):
    cand, br0, seed, out = a
    onez = br0 == "onez"; br = "nom" if onez else br0; tagz = "_1z_mid" if onez else ""
    d = f"{out}/{cand}_{br0}_s{seed}"; os.makedirs(d, exist_ok=True)
    tenv, rxenv = draw(seed)
    if os.environ.get("ATD_DIST"): tenv = dict(tenv, KILN_ATD2_DIST=os.environ["ATD_DIST"].replace("{S}", str(60 + 5 * ((seed - 1) % 5))) + "," + str(seed)); tenv["KILN_ATD2_DIST"] = ("0" + tenv["KILN_ATD2_DIST"][1:]) if onez else tenv["KILN_ATD2_DIST"]  # the one-zone plant has zone 0 only; disturbance of the top zone (docs: ATDWELL2_STUDY.md), seed = the draw of the edge sizes
    if not os.path.exists(d + "/rows_summary.txt"):
        env = dict(os.environ, **CANDS[cand], **tenv, KILN_ATD2_LOG="1")
        p = subprocess.run([sys.executable, OK, BUILD, "--out", d, "--bracket", br, "--ct", "on", "--rows", "at"] + (["--zones", "1", "--tc", "mid"] if onez else []), env=env, capture_output=True, text=True, timeout=30000)
    res = []
    for lvl in ("default", "cone6"):
        f = f"{d}/at_{br}_cton{tagz}_{lvl}_relay.txt"
        if not os.path.exists(f): continue
        t = open(f).read(); r = parse_at(t)
        if r is None: continue
        kt = re.findall(r"\| \S+ \| (\d) \| (\d+) \| (\d+) / (\d+) \|", t); r["ktrue"] = ";".join(x[3] for x in kt) if kt else ""
        r.update(cand=cand, bracket=br0, seed=seed, level=lvl, atd2_used=int("ATD2USED" in t), early=int("ATD2B early" in t))
        g = f"{d}/gains_{br}_cton{tagz}_{lvl}_relay.txt"
        for cp, n in (("14", "c04"), ("15", "c6"), ("16", "c10")):
            if os.path.exists(g) and not os.environ.get("NOFIRE"):
                x = fire(g, br, cp, dict(rxenv, **({"RX_ONEZONE": "1", "KILN_ONEZONE": "1", "KILN_OWNERKILN_ONEZ_TC": "mid"} if onez else {})), d)
                r.update({n + "_h": x[0], n + "_bot": x[1], n + "_mid": x[2], n + "_top": x[3], n + "_trips": x[4]} if x else {n + "_h": "nores"})
        res.append(r)
    return res
if __name__ == "__main__":
    cand, brs, seeds, out = sys.argv[1], sys.argv[2].split(","), [int(s) for s in sys.argv[3].split(",")], sys.argv[4]
    os.makedirs(out, exist_ok=True)
    with ThreadPoolExecutor(int(os.environ.get("J", "8"))) as ex: res = [r for rs in ex.map(job, [(cand, b, s, out) for b in brs for s in seeds]) for r in rs]
    keys = []; [keys.append(k) for r in res for k in r if k not in keys]
    csvp = f"{out}/{cand}{os.environ.get('TAG', '')}.csv"
    w = csv.DictWriter(open(csvp, "w", newline=""), keys); w.writeheader(); w.writerows(res)
    print("wrote", csvp, len(res), "rows")
