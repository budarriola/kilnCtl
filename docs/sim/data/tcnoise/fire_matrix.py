#!/usr/bin/env python3
"""TCNOISE: cone 6 firings through the real executor (sim_realexec) with the noise model off and on at several step sizes, gains of the NOISE-FREE autotune
(nominal ownerkiln, three zones; nominal one-zone), disturbed zone = the top (sim zone 2; one-zone: its only thermocouple).
    python fire_matrix.py <exe dir> <rows dir with nom_z3_n0 and nom_z1_n0> <out dir>      (4 jobs at a time)"""
import os, sys, re, subprocess
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ownerkiln"))
import ownerkiln_rows as o
exe, rows, out = sys.argv[1:4]
os.makedirs(out, exist_ok=True)
rx = os.path.join(exe, "kilnctl_host_tests_sim_realexec.exe")
def job(j):
    plant, amp, extra = j
    tag = "%s%s_A%s%s%s%s" % (plant, ("_zone" + extra["nzone"]) if "nzone" in extra else "", amp, "_filt" if extra.get("filt") else "", ("_kmax" + extra["kmax"]) if "kmax" in extra else "", extra.get("tag", ""))
    env = {"KILN_OWNERKILN_BRACKET": extra.get("br", "nom"), "RX_VARIANT": "3", "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": extra.get("kmax", o.KILN_MAX)}
    if plant == "z3":
        f = os.path.join(rows, extra.get("rows", "nom_z3_n0"), "rxfile_fire_nom_cton.txt" if extra.get("br", "nom") == "nom" else "rxfile_fire_%s_cton.txt" % extra["br"]); nzone = extra.get("nzone", "2")
    else:
        f = os.path.join(rows, "nom_z1_n0", "rxfile_fire6_autotune_nom_cton_1z_top.txt"); nzone = "0"
        env.update({"RX_ONEZONE": "1", "KILN_ONEZONE": "1", "KILN_OWNERKILN_ONEZ_TC": "top"})
    if extra.get("filt"): env["RX_TCNFILT"] = nzone + os.environ.get("TCN_FILT_TAIL", ",0,0.15")
    env.update(RX_FILE=f, RX_PROF="15", RX_TCNTRACE=os.path.join(out, "trace_%s.csv" % tag))
    if amp:
        a = float(amp); env["KILN_TCNOISE"] = "%s,%s,%s,15,%s,%s" % (nzone, a, a * 0.227, extra.get("t0", 940), extra.get("seed", 77))
    full = o.run(rx, env, os.path.join(out, "fire_%s.txt" % tag), o.FIRE_KEEP)
    row = o.firing_row(full) if plant == "z3" else o.onez_firing_row(full)
    line = "%s | %s" % (tag, row); print(line, flush=True); return line
which = sys.argv[4] if len(sys.argv) > 4 else "all"   # all | cycling (noise on the mid and the bottom zone, the ones that cycle in this sim's cone 6 firing)
jobs = []
if which == "all":
    jobs = [("z3", a, {}) for a in ("", "11", "25", "40", "60", "100")] + [("z1", a, {}) for a in ("", "11", "25", "40", "60", "100")]
    jobs += [("z3", "11", {"seed": s, "tag": "_seed%d" % s}) for s in (5, 9, 13)]
elif which == "filter":   # candidate (b) in the loop: the executor reading of the disturbed zone is blanked 50 s after its own relay edge and slew limited to 0.2 C/s (RX_TCNFILT)
    jobs = [("z3", a, {"nzone": "1", "filt": 1}) for a in ("11", "25", "60", "100")] + [("z1", a, {"filt": 1}) for a in ("11", "25", "60", "100")]
    jobs += [("z3", "11", {"nzone": "1", "filt": 1, "seed": s, "tag": "_seed%d" % s}) for s in (5, 9, 13)]
elif which == "kmax":   # the firing peak close to the configured maximum temperature: does the disturbance trip the over-temperature guards (ESP guard 5, Pico S1)?
    jobs = [("z1", a, {"kmax": km, "filt": f}) for km in ("1240", "1225") for a, f in (("", 0), ("11", 0), ("25", 0), ("11", 1), ("25", 1))]
else:
    for zn in ("1", "0"):
        jobs += [("z3", a, {"nzone": zn}) for a in ("11", "25", "40", "60", "100")]
    jobs += [("z3", "11", {"nzone": "1", "seed": s, "tag": "_seed%d" % s}) for s in (5, 9, 13)]
with ThreadPoolExecutor(4) as ex: res = list(ex.map(job, jobs))
open(os.path.join(out, "fire_matrix.txt"), "w", newline="\n").write("\n".join(res) + "\n")
