#!/usr/bin/env python3
"""MIDCURVE-3: firings of the autotune rows with (a) the unscaled K / tau and (b) the pair Accept now stores (s = min(1, 5000/K, 86400/tau), K and tau times s, the loss curve of a scaled zone dropped,
dead time, Kp, Ti unchanged). Host simulation only.
usage: mc3_fire.py <exe_dir_with_realexec> <run_dir (the at_rows files, gains/ is made)> <out.jsonl> --rows a.jsonl,b.jsonl [--arms a,b] [--cones 04,6,10] [--fault weld --fzone 1 --fat 500,700,900] [--fvar 0] [-j 6] [--levels 022,018] [--seeds 0]"""
import argparse, importlib.util, json, os, re, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
spec = importlib.util.spec_from_file_location("at3_run", os.path.join(HERE, "at3_run.py")); A = importlib.util.module_from_spec(spec); spec.loader.exec_module(A)
K_MAX, TAU_MAX = 5000.0, 86400.0
def scale(k, tau):
    s = 1.0
    if k > K_MAX: s = K_MAX / k
    if tau > TAU_MAX and TAU_MAX / tau < s: s = TAU_MAX / tau
    return s
RXZ = re.compile(r"^(RXZ \d+ .*? k )(\S+)( tau )(\S+)( dead .*? lsrc )(\d+)( alpha \S+ beta \S+ tamb \S+ tlo \S+ thi \S+)$")
def arm_lines(rxz, arm):
    out = []; scaled = False
    for l in rxz:
        m = RXZ.match(l)
        if not m or arm == "a": out.append(l); continue
        k, tau = float(m.group(2)), float(m.group(4)); s = scale(k, tau)
        if s == 1.0: out.append(l); continue
        scaled = True
        out.append("%s%.9g%s%.9g%s0 alpha 0 beta 0 tamb 0 tlo 0 thi 0" % (m.group(1), min(k * s, K_MAX), m.group(3), min(tau * s, TAU_MAX), m.group(5)))
    return out, scaled
if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("exe_dir"); ap.add_argument("run_dir"); ap.add_argument("out")
    ap.add_argument("--rows", required=True); ap.add_argument("--arms", default="a,b"); ap.add_argument("--cones", default="04,6,10"); ap.add_argument("--fvar", type=int, default=0); ap.add_argument("-j", type=int, default=6)
    ap.add_argument("--levels", default=""); ap.add_argument("--seeds", default=""); ap.add_argument("--fault", default=""); ap.add_argument("--fzone", default="1"); ap.add_argument("--fat", default="")
    ap.add_argument("--fextra", default=""); ap.add_argument("--only-wide", action="store_true")
    a = ap.parse_args()
    rows = [json.loads(l) for rf in a.rows.split(",") for l in open(os.path.join(a.run_dir, rf))]
    exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe"); work = os.path.join(a.run_dir, "gains"); os.makedirs(work, exist_ok=True)
    jobs = []
    for d in rows:
        if d.get("class") not in ("result", "saveable on request") or not d.get("gains_ok"): continue
        if a.levels and d["level"] not in a.levels.split(","): continue
        if a.seeds and str(d["seed"]) not in a.seeds.split(","): continue
        la, sa = arm_lines(d["rxz"], "a"); lb, sb = arm_lines(d["rxz"], "b")
        if a.only_wide and not sb: continue
        for arm in a.arms.split(","):
            if arm == "b" and not sb: continue   # inside the bounds: both arms are the same file (bit-identical); only arm a is run
            gf = A.gains_file(work, re.sub(r"[^\w.-]", "_", d["key"] + "_" + arm), la if arm == "a" else lb)
            for cone in a.cones.split(","):
                for fat in (a.fat.split(",") if a.fault else [""]):
                    ex = {"RX_PWR_X": "1.0"}
                    if a.fault: ex.update(RX_FAULT=a.fault, RX_FAULT_ZONE=a.fzone, RX_FAULT_AT=fat)
                    for kv in a.fextra.split(";"):
                        if kv: ex.update([kv.split("=", 1)])
                    jobs.append(("%s|%s%s" % (d["key"], arm, ("|" + a.fault + "z" + a.fzone + "@" + fat) if a.fault else ""), exe, gf, cone, d["bracket"], a.fvar, ex))
    print(len(jobs), "firings", flush=True)
    def go(j):
        d = A.run_fire(j); open(a.out, "a", newline="\n").write(json.dumps(d) + "\n"); print(d["name"], d["cl"], d.get("finished"), d.get("cone_err"), d.get("total_h"), d.get("trips"), flush=True); return d
    with ThreadPoolExecutor(a.j) as ex: list(ex.map(go, jobs))
