#!/usr/bin/env python
"""ATLOW Q3: start estimate and checkpoint estimate against the real run time, per plant, from the raw logs of athigh_run.py.
usage: atlow_q3.py <raw_dir> [<raw_dir> ...] -> csv on stdout"""
import re, sys, os, glob, csv, statistics as st
out = csv.writer(sys.stdout)
out.writerow("v,ctot,top,T_stated,state,flags,ticks_h,start_est_h,cp_tick_h,est_cp_remaining_h,cp_pred_total_h,first_resp_mid_s,kprime_mid_x1e3,natural".split(","))
for d in sys.argv[1:]:
    for f in sorted(glob.glob(os.path.join(d, "*.txt"))):
        m = re.match(r"v(\d)_c(\d+)_top(\S+)_T(\d+)\.txt", os.path.basename(f))
        if not m: continue
        t = open(f, errors="replace").read()
        o = re.search(r"owner: ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=0x(\w+) cp_tick=(\d+) peak=(\S+) tau_climb=(\S+) s est_cp=(-?\d+) s", t)
        if not o: continue
        se = re.search(r"start estimate autotune_az_estimate_s\(.*?\) = ([\d.]+) h", t)
        fr = re.search(r"first responses own-relay->\+1C bottom/mid/top (\S+) / (\S+) / (\S+) s.*?k' x1e3 (\S+) / (\S+) / (\S+);", t)
        fl = int(o.group(4), 16)
        natural = bool(fl & 0x100) and not (fl & (0x4000 | 0x800000 | 0x1))  # dwell measured, no reach stop, no budget lowering, no checkpoint stop
        cp = int(o.group(5)); ec = int(o.group(8))
        out.writerow([["nominal", "fast", "slow"][int(m.group(1))], m.group(2), m.group(3), m.group(4), o.group(3), "0x" + o.group(4), o.group(2), se.group(1) if se else "",
                      "%.2f" % (cp / 3600), "%.2f" % (ec / 3600), "%.2f" % ((cp + ec) / 3600), fr.group(2) if fr else "", fr.group(5) if fr else "", int(natural)])
