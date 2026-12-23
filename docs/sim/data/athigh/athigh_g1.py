#!/usr/bin/env python
"""ATHIGH question 3: guard 1 and guard 4 margins per phase on an autotune-shaped profile run by the REAL executor (sim_realexec, as G1SLOW_STUDY.md section 13).
usage: athigh_g1.py <sim_realexec.exe built with docs/sim/data/g1at/g1at_study_thermal_guard.patch> <plant_src_dir = docs/sim/data/g1slow_plants> <work dir> <csv> [relief off rows: --both]
Profile per T: 80 C/h to 120 C + 1 h (candle), 300 C/h to T_cp = 19 + 0.75 (T - 19) + 55 min (checkpoint hold), 300 C/h to T - 100, 150 C/h to T (arrival rate), 2 h at T (settle + dwell).
Bootstrap gains (kp 0.028, Ti 3600 s, no stored model: RX_NOMODEL=7) as the first autotune. Phases for the margins: ramp (setpoint < T_cp), climb (T_cp .. T - 100), settle (>= T - 100)."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, SRC, WD, OUT = sys.argv[1:5]
BOTH = "--both" in sys.argv
JOBS = int(os.environ.get("ATHIGH_JOBS", "10"))
os.makedirs(WD, exist_ok=True)

def plant(v, ct, T, prof):
    base = 22000 if ct <= 33000 else 22000
    L = open(os.path.join(SRC, "R_%d_%d.txt" % (v, 22000 if ct == 22000 else 33000 if ct == 33000 else 22000))).read().splitlines()
    o = []
    for l in L:
        if l.startswith("RXPROF"): continue
        if l.startswith("RXPLANT"): l = re.sub(r"ctot \S+", "ctot %d" % ct, l)
        if l.startswith("RXZ"):
            l = re.sub(r" kp [-0-9.e+]+", " kp 0.0280", l); l = re.sub(r" ki [-0-9.e+]+", " ki 0.0000078", l); l = re.sub(r" range [-0-9.e+]+", " range 9000", l)
        o.append(l)
    tcp = 19 + 0.75 * (T - 19)
    if prof == "A":   # 300 C/h to T - 100, 150 C/h over the last 100 C (the engine's rates when the plant can follow them)
        o.append("RXPROF 0 cone 19 xc 19 lpc 1.82530647 planf 1.0 n 4 | 80 120 3600 300 %.1f 3300 300 %.1f 0 150 %.1f 7200 | autotune-shaped to T %d" % (tcp, T - 100, T, T))
    else:             # B: 150 C/h from the checkpoint to T (the rate the start estimate and a slow plant can follow)
        o.append("RXPROF 0 cone 19 xc 19 lpc 1.82530647 planf 1.0 n 3 | 80 120 3600 300 %.1f 3300 150 %.1f 7200 | autotune-shaped (150 C/h climb) to T %d" % (tcp, T, T))
    fn = os.path.join(WD, "P_%s_%d_%d_%d.txt" % (prof, v, ct, T))
    open(fn, "w", newline="\n").write("\n".join(o) + "\n")
    return fn

def run(j):
    fn = plant(j["v"], j["ct"], j["T"], j["prof"])
    env = dict(os.environ, RX_MAX_RAMP="300", RX_NOMODEL="7", RX_QUIET="1", G1AT_LOG="1", RX_MAX_H="20", RX_FILE=fn, RX_PROF="0", RX_G4PEAK="1", RX_G4DBG="0,99999999")
    if j["top"] != "stock": env["RX_WEAK_FRAC"] = j["top"]; env["RX_WEAK_ZONE"] = "2"
    if j["relief"] == "off": env["G1AT_NORELIEF"] = "1"
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3000)
    return j, p.stdout + p.stderr

def parse(j, t):
    T = j["T"]; tcp = 19 + 0.75 * (T - 19)
    ph = lambda sp: "ramp" if sp < tcp else ("climb" if sp < T - 100 else "settle")
    r = dict(prof=j["prof"], v=["nominal", "fast", "slow"][j["v"]], ctot=j["ct"], top=j["top"], T=T, relief=j["relief"])
    row = re.search(r"^ROW .*end of run (\d+) s .*finished (\d) faulted (\d)", t, re.M)
    r["end_s"] = row.group(1) if row else ""
    r["end"] = ("done" if row and row.group(2) == "1" else "fault" if row and row.group(3) == "1" else "capped") if row else "?"
    rf = re.search(r"^TRIP .*? t=(\d+) s .*?zone (\d) guard (\d+) .*?RUN-FAULT: (.*)$", t, re.M)
    pico = re.search(r"^TRIP .*? t=(\d+) s .*?guard (1\d\d) ", t, re.M)
    g4t = re.findall(r"G4DBG t=(\d+) z(\d) meas [-\d.]+ sp ([-\d.]+) ", t)
    tph = ""
    if rf and g4t:
        sps = [float(sp) for tt, z, sp in g4t if abs(int(tt) - int(rf.group(1))) <= 10 and int(z) == int(rf.group(2)) - 1]
        tph = ph(sps[0]) if sps else ""
    r["trip"] = ("G%s z%s @%ss (%s phase) %s" % (rf.group(3), rf.group(2), rf.group(1), tph or "?", rf.group(4)[:60].replace(",", ";"))) if rf else ""
    r["pico_trip"] = ("P%s@%s" % (pico.group(2), pico.group(1))) if pico else ""
    ws = re.findall(r"G1AT W t=(\d+) z=(\d) rd=([-\d.]+) sp=([-\d.]+) delta=([-\d.]+) exp=([-\d.]+) margin=([-\d.]+) g1r=(\d) ctr=(\d) would=(\d) saved=(\d) ctsec=[-\d.]+ dutysec=[-\d.]+ el=[-\d.]+ rail=(\d)", t)
    rail = [w for w in ws if w[11] == "1"]
    r["g1_windows"] = len(ws); r["g1_rail_windows"] = len(rail)
    r["g1_ct_saved"] = sum(1 for w in ws if w[10] == "1"); r["g1_rule_d"] = sum(1 for w in ws if w[7] == "1"); r["g1_would_trip"] = sum(1 for w in ws if w[9] == "1")
    for p_ in ("ramp", "climb", "settle"):
        m = [(float(w[6]), int(w[0]), w[1], float(w[2])) for w in rail if ph(float(w[3])) == p_]
        r["g1_min_margin_" + p_] = ("%.1f @%ss z%s %.0fC" % (min(m)[0], min(m)[1], min(m)[2], min(m)[3])) if m else ""
    # guard 4: sustained-excursion clock ("elapsed", trip at 600 s) per phase of the setpoint
    g4 = re.findall(r"G4DBG t=(\d+) z(\d) meas ([-\d.]+) sp ([-\d.]+) err [-\d.]+ act [-\d.]+ settled \d inband \d elapsed ([-\d.]+) ", t)
    for p_ in ("ramp", "climb", "settle"):
        m = [(float(e), int(tt), z) for tt, z, meas, sp, e in g4 if ph(float(sp)) == p_]
        r["g4_max_clock_" + p_] = ("%.0f s @%ss z%s" % max(m)) if m else ""
    pk = re.search(r"G4PEAK .*", t)
    r["g4peak"] = pk.group(0)[:80].replace(",", ";") if pk else ""
    for m in re.finditer(r"peakS (\d+) (\d+) (\d+)", t): r["peakS"] = "/".join(m.groups())
    return r

if __name__ == "__main__":
    jobs = []
    for prof, v, ct, top, T, relief in itertools.product(("A", "B"), (0, 2), (22000, 33000, 66000), ("stock", "0.819"), (1000, 1100, 1200, 1220, 1250, 1290), ("on", "off") if BOTH else ("on",)):
        jobs.append(dict(prof=prof, v=v, ct=ct, top=top, T=T, relief=relief))
    rows = []
    with ThreadPoolExecutor(JOBS) as ex:
        for j, t in ex.map(run, jobs):
            open(os.path.join(WD, "raw_%s_%d_%d_%s_%d_%s.txt" % (j["prof"], j["v"], j["ct"], j["top"], j["T"], j["relief"])), "w").write(t[-20000:] if len(t) > 20000 else t)
            rows.append(parse(j, t))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys); w.writeheader(); w.writerows(rows)
    print("rows", len(rows))
