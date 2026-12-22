#!/usr/bin/env python3
"""Q3 of docs/sim/STEPFAULT_STUDY.md: where the real executor's extra time over the plan comes from, per segment (measure only).
  python stepfault_q3.py --exe <sim_realexec.exe> --plants <dir> --out <csv> --segout <csv> [--jobs N]
Fires every plant file profile (0..17, no fault, RX_MAX_RAMP=1000) with RX_TRACE and splits the time by segment: ramp / dwell planned vs actual, and the
executor's own counters inside each segment (ramp-assist stretch seconds, arrival-gate wait seconds, ramp-lock seconds, lead back-off seconds).
"""
import argparse, csv, os, re, subprocess, tempfile, itertools
import numpy as np
from concurrent.futures import ThreadPoolExecutor
from stepfault_study import RES, ROW, load_trace, PLANTS


def plan_of(plant_file, idx):
    for line in open(plant_file):
        m = re.match(r"RXPROF (\d+) cone (\S+) xc (\S+) lpc (\S+) planf (\S+) n (\d+) \|(.*)\| (.*)", line)
        if m and int(m.group(1)) == idx:
            n = int(m.group(6)); v = m.group(7).split()
            segs = [(float(v[3 * k]), float(v[3 * k + 1]), float(v[3 * k + 2])) for k in range(n)]  # rate C/h, target, hold s
            return m.group(8).strip(), segs
    return None, None


def plan_times(segs, start=20.0):
    out = []; t = 0.0; prev = start
    for rate, tgt, hold in segs:
        ramp = abs(tgt - prev) / rate * 3600.0 if rate > 0 else 0.0
        out.append((t, ramp, hold)); t += ramp + hold; prev = tgt
    return out, t


def nseg_ok(segs):
    return len(segs) > 1


def one(exe, pfile, idx, td):
    name, segs = plan_of(pfile, idx)
    env = dict(os.environ, RX_MAX_RAMP="1000", RX_QUIET="1", RX_FILE=pfile, RX_PROF=str(idx))
    tp = os.path.join(td, "q3_%d_%d.csv" % (os.getpid(), abs(hash((pfile, idx))) % 10**9)); env["RX_TRACE"] = tp
    txt = subprocess.run([exe], env=env, capture_output=True, text=True, timeout=1800).stdout
    mres, mrow = RES.search(txt), ROW.search(txt)
    if not mres: return None, []
    hours = float(mres.group(1)); pt, plan_total = plan_times(segs)
    if nseg_ok(segs) and segs[-1][1] < segs[-2][1]: plan_total = pt[-1][0]  # hold end = start of a final cool (the harness definition), so the plan time to compare is the start of that segment
    tr = load_trace(tp); os.remove(tp)
    t = tr["t"]; seg = tr["seg"]; nseg = len(segs)
    rows = []
    for k in range(nseg):
        idxs = np.nonzero(seg == k)[0]
        if len(idxs) == 0: continue
        a, b = idxs[0], idxs[-1]
        t0 = float(t[a]) - 10.0; t1 = float(t[b])
        dw = np.nonzero((seg == k) & (tr["dwell"] > 0))[0]
        t_dw = float(t[dw[0]]) - 10.0 if len(dw) else t1
        st0 = tr["stretch"][a - 1] if a > 0 else 0.0; aw0 = tr["arrwait"][a - 1] if a > 0 else 0.0
        rows.append(dict(plant=os.path.basename(pfile)[:-4], prof=idx, pname=name, seg=k, rate=segs[k][0], target=segs[k][1], plan_hold_s=segs[k][2],
                         plan_start_s=round(pt[k][0]), plan_ramp_s=round(pt[k][1]), act_start_s=round(t0), act_ramp_s=round(t_dw - t0), act_dwell_s=round(t1 - t_dw),
                         d_stretch_s=round(float(tr["stretch"][b] - st0)), d_arrwait_s=round(float(tr["arrwait"][b] - aw0)),
                         lock_s=round(float(np.sum((seg == k) & (tr["lock"] > 0)) * 10)), gate_s=round(float(np.sum((seg == k) & (tr["gate"] > 0)) * 10)),
                         backoff_s=round(float(np.sum((seg == k) & ((tr["bo0"] > 0) | (tr["bo1"] > 0) | (tr["bo2"] > 0))) * 10)), max_backoff_c=float(max(tr["bo0"][seg == k].max(), tr["bo1"][seg == k].max(), tr["bo2"][seg == k].max()))))
    hold_end_plan = None
    summ = dict(plant=os.path.basename(pfile)[:-4], prof=idx, pname=name, nseg=nseg, plan_h=round(plan_total / 3600.0, 3), real_h=hours, extra_h=round(hours - plan_total / 3600.0, 3),
                end=("done" if mrow and mrow.group(4) == "1" else ("fault" if mrow and mrow.group(5) == "1" else "capped")),
                cone_bot=float(mres.group(2)), cone_mid=float(mres.group(3)), cone_top=float(mres.group(4)),
                stretch_h=round(float(tr["stretch"].max()) / 3600.0, 3), arrwait_h=round(float(tr["arrwait"].max()) / 3600.0, 3), lock_h=round(float(np.sum(tr["lock"] > 0) * 10) / 3600.0, 3),
                backoff_h=round(float(np.sum((tr["bo0"] > 0) | (tr["bo1"] > 0) | (tr["bo2"] > 0)) * 10) / 3600.0, 3))
    return summ, rows


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--exe", required=True); ap.add_argument("--plants", required=True); ap.add_argument("--out", required=True); ap.add_argument("--segout", required=True); ap.add_argument("--jobs", type=int, default=20)
    a = ap.parse_args(); td = tempfile.mkdtemp(prefix="q3_")
    jobs = [(os.path.join(a.plants, p + ".txt"), i) for p in PLANTS for i in range(18)]
    with ThreadPoolExecutor(max_workers=a.jobs) as ex: res = list(ex.map(lambda j: one(a.exe, j[0], j[1], td), jobs))
    summ = [r[0] for r in res if r[0]]; segs = [x for r in res for x in r[1]]
    for path, rows in ((a.out, summ), (a.segout, segs)):
        with open(path, "w", newline="") as f:
            w = csv.DictWriter(f, fieldnames=list(rows[0].keys()), lineterminator="\n"); w.writeheader(); w.writerows(rows)
    try: os.rmdir(td)
    except OSError: pass


if __name__ == "__main__": main()
