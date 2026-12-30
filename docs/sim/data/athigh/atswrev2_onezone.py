#!/usr/bin/env python
"""atswrev2: one-zone kiln gate. usage: onezone.py <m1 exe> <out.csv>. Presets size_20min_1z and size_1h_1z_b20, T 910/1000/1100/1200, noise 0.3/1.0, healthy and a drift fault (0.3 C/min, at 300 and 900 s)."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT = sys.argv[1:3]
def run(j):
    T, n, fault, at = j
    env = dict(os.environ, KILN_M1_ONLY="atswrev1z", KILN_M1_TTEST=str(T), KILN_M1_NOISE=str(n), KILN_G1AT_RLFAULT=fault, KILN_G1AT_RLAT=str(at))
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3000)
    rows = []
    for m in re.finditer(r'ATSW1Z preset (\S+) T (\d+) state (\d+) flags 0x([0-9A-F]+) relay_seen (\d) reason "(.*?)"', p.stdout):
        rows.append(dict(preset=m.group(1), T=T, noise=n, fault=fault or "none", at=at if fault else "", state=m.group(3), flags=m.group(4), relay_seen=m.group(5), reason=m.group(6).replace(",", ";")))
    return rows
jobs = [(T, n, "", 0) for T, n in itertools.product((910, 1000, 1100, 1200), (0.3, 1.0))] + [(T, n, "drift:0:0.3", a) for T, n, a in itertools.product((910, 1000, 1100, 1200), (0.3, 1.0), (300, 900))]
with ThreadPoolExecutor(12) as ex: res = list(ex.map(run, jobs))
rows = [r for rs in res for r in rs]
with open(OUT, "w", newline="") as fh:
    w = csv.DictWriter(fh, fieldnames=["preset","T","noise","fault","at","state","flags","relay_seen","reason"]); w.writeheader(); w.writerows(rows)
print("wrote", OUT, len(rows))
