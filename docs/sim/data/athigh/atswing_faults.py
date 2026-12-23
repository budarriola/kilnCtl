#!/usr/bin/env python
"""atswing: relay-phase fault rows (the g1at fault classes) at a stated test temperature, for one swing-bar candidate.
usage: atswing_faults.py <sim_tube_study.exe> <out.csv> <T_test> [rlat,rlat...]   env ATSW_CAND (candidate number), ATSW_JOBS
Rows: plants nominal and slow (x1), 7 fault classes x 3 zones x injection times (default 300 and 900 s after the relay began); KILN_TUBE_CT=1 (current sensor on every zone)."""
import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT, T = sys.argv[1:4]
RLATS = [int(x) for x in (sys.argv[4].split(",") if len(sys.argv) > 4 else ["300", "900"])]
JOBS = int(os.environ.get("ATSW_JOBS", "10"))
def run(job):
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_OWNERREAL_VARIANTS=str(job["v"]), KILN_G1AT_ATONLY="1", KILN_TUBE_CT="1")
    if T != "default": env["KILN_TUBE_TTEST"] = T
    env["KILN_G1AT_RLFAULT"] = "%s:%d:%s" % (job["fault"], job["zone"], job.get("rate") or 0)
    env["KILN_G1AT_RLAT"] = str(job["rlat"])
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3000)
    return job, p.stdout + p.stderr
def parse(job, txt):
    r = dict(job)
    m = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s \(([\d.]+) h\), T_test (\d+) C, dwell (\d+) s, peak (\d+) C, reason "(.*?)"', txt)
    if m: r.update(state=m.group(2), flags="0x" + m.group(3), end_s=m.group(4), hours=m.group(5), T_taken=m.group(6), reason=m.group(9).replace(",", ";")[:110])
    ph = re.search(r"RELAY@(\d+)s", txt); r["relay_start_s"] = ph.group(1) if ph else ""
    f = re.search(r'G1AT_RLF kind (\d+) zone (\d) inject_relay_s (\d+) end_tick (\d+) relay_ticks (\d+) state (\d+) flags 0x([0-9A-F]+) peakS (\d+) (\d+) (\d+) reason "(.*?)"', txt)
    if f:
        r.update(end_tick=f.group(4), peak_true=f.group(8) + "/" + f.group(9) + "/" + f.group(10), peak_max=max(int(f.group(8)), int(f.group(9)), int(f.group(10))), rl_reason=f.group(11).replace(",", ";")[:110], delay_s=int(f.group(4)) - int(f.group(3)))
    return r
if __name__ == "__main__":
    jobs = [dict(cand=os.environ.get("ATSW_CAND", "0"), T=T, v=v, fault=f[0], rate=f[1], zone=z, rlat=a) for v, f, z, a in itertools.product((0, 2), (("dead", None), ("k4", None), ("weld", None), ("pulled", None), ("slide", 0.3), ("slide", 1.0), ("stuck", None)), (0, 1, 2), RLATS)]
    with ThreadPoolExecutor(JOBS) as ex: rows = [parse(j, t) for j, t in ex.map(run, jobs)]
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as fh:
        w = csv.DictWriter(fh, fieldnames=keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
    print("wrote", OUT, len(rows))
