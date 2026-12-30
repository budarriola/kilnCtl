#!/usr/bin/env python3
"""hc_run.py: cone firings of ownerkiln3 autotune rows at a hold (peak lowered so the plan is exactly the cone). Host sim only.
usage: hc_run.py <exe> <out dir> <jobs.json | --rows file.jsonl> [--holds 30,60] [--cones 6] [--vars 0,1,2] [-j 4] [--env K=V;K=V] [--tag t]"""
import argparse, json, os, re, subprocess, sys, importlib.util
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
L = os.environ.get('HC_AT3', 'C:/wt/holdcap_aqnsjc/docs/sim/data/at_ownerkiln3')
spec = importlib.util.spec_from_file_location("at3_run", os.path.join(L, "at3_run.py")); A = importlib.util.module_from_spec(spec); spec.loader.exec_module(A)
PEAK = {('04', 0): 1064, ('04', 10): 1056.8, ('04', 30): 1049, ('04', 60): 1041, ('04', 180): 1023, ('6', 0): 1221, ('6', 10): 1212.79, ('6', 30): 1201, ('6', 60): 1190, ('6', 180): 1168,
        ('10', 0): 1285, ('10', 10): 1276.18, ('10', 30): 1265, ('10', 60): 1255, ('10', 180): 1233}
def prof_line(cone, hold, planf=1.0):
    pk = PEAK[(cone, hold)]; h = hold * 60
    if cone == '04': return "RXPROF 14 cone 19 xc 19 lpc 1.82530647 planf %.9f n 3 | 60 90 3600 150 %.4f 0 60 %.4f %d | h%d cone 04" % (planf, pk - 100, pk, h, hold)
    if cone == '6': return "RXPROF 15 cone 29 xc 29 lpc 0.604096545 planf %.9f n 2 | 150 %.4f 0 60 %.4f %d | h%d cone 6" % (planf, pk - 100, pk, h, hold)
    return "RXPROF 16 cone 33 xc 33 lpc 0.516750028 planf %.9f n 3 | 80 120 3600 100 %.4f 0 60 %.4f %d | h%d cone 10" % (planf, pk - 100, pk, h, hold)
PIDX = {'04': 14, '6': 15, '10': 16}
def gfile(out, name, rxz, cone, hold, exe):
    keep = [l for l in open(A.GAINS_L).read().splitlines() if l.startswith("RXPROF") and int(l.split()[1]) not in (14, 15, 16)]
    f = os.path.join(out, "g_%s_%s_%d.txt" % (re.sub(r"[^\w.-]", "_", name), cone, hold))
    open(f, "w", newline="\n").write("\n".join(rxz + keep + [prof_line(cone, hold)]) + "\n")
    o = subprocess.run([exe], env=dict(os.environ, RX_FILE=f, RX_PROF=str(PIDX[cone]), RX_PLANF_CALC="1", RX_VARIANT="5"), capture_output=True, text=True).stdout
    m = re.search(r"PLANF xc \d+ planf ([\d.]+)", o)
    if m: open(f, "w", newline="\n").write("\n".join(rxz + keep + [prof_line(cone, hold, float(m.group(1)))]) + "\n")
    return f
def fire(exe, f, cone, bracket, var, extra):
    env = {"KILN_OWNERKILN_BRACKET": bracket, "RX_VARIANT": "5", "RX_MAX_H": "60", "RX_QUIET": "1", "RX_KILN_MAX": "1355", "RX_FILE": f, "RX_PROF": str(PIDX[cone])}
    env.update(A.FIRE_VARS[var]); env.update(extra)
    e = dict(os.environ); e.update(env)
    o = subprocess.run([exe], env=e, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    d = {}
    m = re.search(r"ROW .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", o)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS (\d+) (\d+) (\d+) trips (\d+)", o)
    if m: d.update(total_h=float(m.group(2)), finished=int(m.group(3)), faulted=int(m.group(4)))
    if r: d.update(cone_err=[float(r.group(i)) for i in (2, 3, 4)], peakS=[int(r.group(i)) for i in (5, 6, 7)], trips=int(r.group(8)))
    d["trip"] = [t[:100] for t in re.findall(r"(?:TRIP|Pico S)[^\n]*", o)[:2]]
    d["finshort"] = (re.search(r"FINSHORT ([^\n]*)", o).group(1)[:100] if "FINSHORT" in o else "")
    wr = re.search(r"weak_release[^\n]*reason (\d)", o); d["wr"] = wr.group(1) if wr else ""
    return d, o
if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("exe"); ap.add_argument("out"); ap.add_argument("--rows", required=True)
    ap.add_argument("--holds", default="30,60"); ap.add_argument("--cones", default="6"); ap.add_argument("--vars", default="0,1,2"); ap.add_argument("-j", type=int, default=4)
    ap.add_argument("--env", default=""); ap.add_argument("--keys", default=""); ap.add_argument("--tag", default="x"); ap.add_argument("--save", action="store_true")
    a = ap.parse_args(); os.makedirs(a.out, exist_ok=True)
    extra = dict(kv.split("=", 1) for kv in a.env.split(";") if kv)
    rows = [json.loads(l) for rf in a.rows.split(",") for l in open(rf)]
    jobs = []
    for d in rows:
        if d.get("class") not in ("result", "saveable on request") or not d.get("gains_ok"): continue
        if a.keys and not any(k in d["key"] for k in a.keys.split(",")): continue
        for c in a.cones.split(","):
            for h in map(int, a.holds.split(",")):
                f = gfile(a.out, d["key"], d["rxz"], c, h, a.exe)
                for v in map(int, a.vars.split(",")): jobs.append((d["key"], c, h, v, f, d["bracket"]))
    def go(j):
        k, c, h, v, f, b = j
        r, o = fire(a.exe, f, c, b, v, extra); r.update(key=k, cone=c, hold=h, var=v, tag=a.tag)
        if a.save: open(os.path.join(a.out, "o_%s_%s_%d_v%d_%s.txt" % (re.sub(r"[^\w.-]", "_", k), c, h, v, a.tag)), "w").write(o)
        open(os.path.join(a.out, "res_%s.jsonl" % a.tag), "a").write(json.dumps(r) + "\n")
        print(k, c, h, v, r.get("cone_err"), r.get("total_h"), r.get("trips"), r.get("finshort"), flush=True); return r
    with ThreadPoolExecutor(a.j) as ex: list(ex.map(go, jobs))
