#!/usr/bin/env python
"""atswrev2: measure the response amplitude A/h per zone per relay cycle (scratch build that logs ATRESP lines and ends nothing).
usage: atswrev2_meas.py <exe> <out.csv> <set> [noise]   sets: main real lag drift faults910 faults1200
One row per (run, cycle, zone): set, key, noise, cyc, zone, n, period, h, A, A/h, plus the run's state."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, SET = sys.argv[1:4]
NOISE = sys.argv[4] if len(sys.argv) > 4 else "0.3"
JOBS = int(os.environ.get("ATSWREV_JOBS", "12"))
BASE = dict(KILN_TUBE_PART="ownerreal", KILN_G1AT_ATONLY="1", KILN_TUBE_CT="1", KILN_ATHIGH_RELIEF="1", KILN_G1AT_NOISE=NOISE)
def jobs():
    if SET == "main":
        for T, v, ct, top in itertools.product((910, 1000, 1100, 1200, 1220, 1250, 1290), (0, 1, 2), (22000, 33000), ("stock", "1.0", "0.7")):
            e = dict(KILN_OWNERREAL_VARIANTS=v, KILN_TUBE_TTEST=T, KILN_TUBE_CTOT=ct); 
            if top != "stock": e["KILN_G1AT_TOPRATIO"] = top
            yield "T%d_v%d_c%d_top%s" % (T, v, ct, top), e
    elif SET == "real":
        for T, v, ct, top in itertools.product((910, 1000, 1100, 1200, 1220, 1250, 1290), (0, 2), (44000, 66000), ("stock", "0.7")):
            e = dict(KILN_OWNERREAL_VARIANTS=v, KILN_TUBE_TTEST=T, KILN_TUBE_CTOT=ct)
            if top != "stock": e["KILN_G1AT_TOPRATIO"] = top
            yield "T%d_v%d_c%d_top%s" % (T, v, ct, top), e
    elif SET == "lag":
        base = [0.3997, 0.7161, 0.9502]
        biases = []
        for z, vals in ((2, (0.5, 0.3, 0.2, 0.16, 0.12, 0.09, 0.07)), (1, (0.5, 0.35, 0.25, 0.18, 0.13, 0.1)), (0, (0.3, 0.25, 0.2, 0.15, 0.11, 0.08, 0.06))):
            for x in vals:
                b = list(base); b[z] = x; biases.append(",".join(str(y) for y in b))
        Ts = [int(x) for x in os.environ.get("LAG_T", "910,1000,1100,1200,1220").split(",")]
        for v, c, T, bi in itertools.product((0, 1, 2), (22000, 33000), Ts, biases):
            yield "v%d_c%d_T%d_b%s" % (v, c, T, bi), dict(KILN_OWNERREAL_VARIANTS=v, KILN_TUBE_CTOT=c, KILN_TUBE_TTEST=T, KILN_TUBE_BIAS=bi)
    elif SET == "lag2":   # the two other zones fast (slowest over median first response up to 2.5 and more), the slowed zone at each position in turn
        base = [0.7161, 0.7161, 0.9502]
        biases = []
        for z in (0, 1, 2):
            for x in (0.3, 0.2, 0.15, 0.1, 0.08, 0.06, 0.05, 0.04):
                b = list(base); b[z] = x; biases.append(",".join(str(y) for y in b))
        Ts = [int(x) for x in os.environ.get("LAG_T", "910,1000,1100,1200,1220").split(",")]
        for v, c, T, bi in itertools.product((0, 1, 2), (22000, 33000), Ts, biases):
            yield "v%d_c%d_T%d_b%s" % (v, c, T, bi), dict(KILN_OWNERREAL_VARIANTS=v, KILN_TUBE_CTOT=c, KILN_TUBE_TTEST=T, KILN_TUBE_BIAS=bi)
    elif SET == "drift":
        rates = [0.0] + [s * x for x in (0.25, 0.3, 0.4, 0.5, 0.6, 1.0) for s in (1, -1)]
        plants = [("stock", 1200), ("1.0", 1220), ("stock", 1000)]
        for (top, T), z, r, a in itertools.product(plants, (0, 1, 2), rates, (300, 900)):
            e = dict(KILN_OWNERREAL_VARIANTS=0, KILN_TUBE_CTOT=22000, KILN_TUBE_TTEST=T, KILN_G1AT_RLAT=a, KILN_G1AT_RLFAULT="drift:%d:%s" % (z, r))
            if top != "stock": e["KILN_G1AT_TOPRATIO"] = top
            yield "top%s_T%d_z%d_r%s_at%d" % (top, T, z, r, a), e
    elif SET.startswith("faults"):
        T = SET[6:]
        for v, f, z, a in itertools.product((0, 2), (("dead", None), ("k4", None), ("weld", None), ("pulled", None), ("slide", 0.3), ("slide", 1.0), ("stuck", None)), (0, 1, 2), (300, 900)):
            e = dict(KILN_OWNERREAL_VARIANTS=v, KILN_G1AT_RLFAULT="%s:%d:%s" % (f[0], z, f[1] or 0), KILN_G1AT_RLAT=a)
            if T != "default": e["KILN_TUBE_TTEST"] = T
            yield "v%d_%s_%s_z%d_at%d" % (v, f[0], f[1], z, a), e
def run(j):
    key, e = j
    env = dict(os.environ, **BASE); env.update({k: str(v) for k, v in e.items()})
    if SET not in ("drift",) and not SET.startswith("faults"): env["KILN_TUBE_NOISE"] = NOISE  # healthy rows: the plant's reading noise; the drift harness noise is KILN_G1AT_NOISE only (the plant stays 0.3 as in the first build)
    if "KILN_G1AT_TOPRATIO" not in e: env.pop("KILN_G1AT_TOPRATIO", None)
    if SET.startswith("faults"): env.pop("KILN_ATHIGH_RELIEF", None); 
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3400)
    return key, p.stdout + p.stderr
rows = []
with ThreadPoolExecutor(JOBS) as ex:
    for key, t in ex.map(run, list(jobs())):
        st = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s', t)
        rs = re.search(r'reason "(.*?)"', t)
        fr = re.search(r'first responses own-relay->\+1C bottom/mid/top (\d+) / (\d+) / (\d+)', t)
        rt = re.search(r'relay ticks (\d+)', t)
        rf = re.search(r'G1AT_RLF kind (\d+) zone (\d) inject_relay_s (\d+) end_tick (\d+) relay_ticks (\d+)', t)
        base = dict(set=SET, key=key, noise=NOISE, state=st.group(2) if st else "", reason=(rs.group(1)[:70].replace(",", ";") if rs else ""), fr="/".join(fr.groups()) if fr else "", rt=rt.group(1) if rt else "", inject=rf.group(3) if rf else "", end_tick=rf.group(4) if rf else "", relay_ticks=rf.group(5) if rf else "")
        found = False
        for m in re.finditer(r"ATRESP cyc (\d+) zone (\d) n (\d+) period (\d+) h ([\d.]+) A (-?[\d.]+) start (\d+)", t):
            found = True
            h, a = float(m.group(5)), float(m.group(6))
            rows.append(dict(base, cyc=m.group(1), zone=m.group(2), n=m.group(3), period=m.group(4), h=h, A=a, start=m.group(7), Ah=(a / h if a >= 0 and h > 0 else -1)))
        if not found: rows.append(dict(base, cyc="", zone="", n="", period="", h="", A="", Ah=""))
with open(OUT, "w", newline="") as fh:
    w = csv.DictWriter(fh, fieldnames=["set","key","noise","state","reason","fr","rt","inject","end_tick","relay_ticks","cyc","zone","n","period","h","A","start","Ah"]); w.writeheader(); w.writerows(rows)
print("wrote", OUT, len(rows), "rows")
