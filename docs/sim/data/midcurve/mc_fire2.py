#!/usr/bin/env python3
"""MIDCURVE-2 (adds --pwr: element power fractions, RX_PWR_X; candidate column gets @pNN). MIDCURVE Q3: firings (cones 04, 6, 10; nominal supply by default) with the gains of each autotune row, the middle zone's loss curve replaced by a candidate. Host simulation only.
usage: mc_fire.py <exe_dir_with_realexec> <run_dir (at_rows*.jsonl, mc_trace.json)> <out.jsonl> [--cands today,C3_ends_mean_shape,C4_radiative] [--variant 5] [--fvar 0] [-j 6] [--rows at_rows.jsonl,...]"""
import argparse, importlib.util, json, os, re, sys
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
from mclib import *
spec = importlib.util.spec_from_file_location("at3_run", os.path.join(HERE, "at3_run.py")); A = importlib.util.module_from_spec(spec); spec.loader.exec_module(A)
ap = argparse.ArgumentParser(); ap.add_argument("exe_dir"); ap.add_argument("run_dir"); ap.add_argument("out")
ap.add_argument("--cands", default="today,C3_ends_mean_shape,C4_radiative"); ap.add_argument("--fvar", type=int, default=0); ap.add_argument("-j", type=int, default=6)
ap.add_argument("--rows", default="at_rows.jsonl,at_rows_1000.jsonl"); ap.add_argument("--cones", default="04,6,10"); ap.add_argument("--variant", default="5"); ap.add_argument("--pwr", default="1.0")
a = ap.parse_args()
tr = {t["run"]: t for t in json.load(open(os.path.join(a.run_dir, "mc_trace.json")))}
rows = [json.loads(l) for rf in a.rows.split(",") if os.path.exists(os.path.join(a.run_dir, rf)) for l in open(os.path.join(a.run_dir, rf))]
exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe"); work = os.path.join(a.run_dir, "gains"); os.makedirs(work, exist_ok=True)
def patch_mid(rxz, cand, r):
    if cand == "today": return list(rxz)
    c = candidates(r)[cand]; out = []
    for l in rxz:
        if l.startswith("RXZ 1 "):
            l = re.sub(r"lsrc \d+ alpha \S+ beta \S+ tamb \S+ tlo \S+ thi \S+", "lsrc 2 alpha %.9g beta %.9g tamb %.4f tlo %.4f thi %.4f" % (c[0], c[1] * 1e-9, TA, r["t_cp"], r["t_test"]), l)
        out.append(l)
    return out
jobs = []
for d in rows:
    if d.get("class") not in ("result", "saveable on request") or not d.get("gains_ok"): continue
    name = "%s_%s_%s_nom" % (d["level"], d["seed"], d["tag"]) if False else None
    key = [k for k in tr if k.startswith("%s_cold_%s_%d_%s" % (d["tag"], d["level"], d["seed"], d["bracket"]))]
    if not key: continue
    r = tr[key[0]]
    for cand in a.cands.split(","):
        gf = A.gains_file(work, re.sub(r"[^\w.-]", "_", d["key"] + "_" + cand), patch_mid(d["rxz"], cand, r))
        for pw in a.pwr.split(","):
            for cone in a.cones.split(","): jobs.append((d["key"] + "|" + cand + "@p%d" % round(float(pw) * 100), exe, gf, cone, d["bracket"], a.fvar, {"RX_VARIANT": a.variant, "RX_PWR_X": pw}))
print(len(jobs), "firings", flush=True)
def go(j):
    d = A.run_fire(j); open(a.out, "a", newline="\n").write(json.dumps(d) + "\n"); print(d["name"], d["cl"], d.get("finished"), d.get("cone_err"), d.get("total_h"), d.get("trips"), flush=True); return d
with ThreadPoolExecutor(a.j) as ex: list(ex.map(go, jobs))
