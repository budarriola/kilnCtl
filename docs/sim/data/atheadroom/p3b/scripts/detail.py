#!/usr/bin/env python3
"""One ownerkiln autotune row with the scratch prints, filtered (AT-HEADROOM P3b/P4).
  python detail.py EXE OUT BRACKET CT(on|off) LEVEL(cone6|default) [KEY:VAL;KEY:VAL] [--zones 3]
Same envs as docs/sim/data/ownerkiln/ownerkiln_rows.py 'at' rows; KILN_TUBE_KP=1 adds the plant's true hold table (HOLD true at ... C, ok below about 1000 C) and the scratch HRC lines.
Keeps: autotune: state, phases, result zone, HRC FIRE / DWELL_FINISH / zone / B4, HOLD true, hold duty zone."""
import os, re, subprocess, sys
exe, out, br, ct, lvl = sys.argv[1:6]
extra = sys.argv[6] if len(sys.argv) > 6 else ""
env = dict(os.environ)
env.update({"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": "1355", "KILN_TUBE_KP": "1"})
if lvl == "cone6": env["KILN_TUBE_TTEST"] = "1222.2"
if ct == "on": env["KILN_TUBE_CT"] = "1"; env["KILN_ATHIGH_RELIEF"] = "1"
for kv in extra.split(";"):
    if kv: k, _, v = kv.partition(":"); env[k] = v
p = subprocess.run([exe], capture_output=True, text=True, env=env)
keep = re.compile(r"(autotune: state|  phases|  result zone|HRC FIRE|HRC DWELL|HRC   zone|HRC B4|HOLD true|  hold duty zone|RXZ )")
open(out, "w", newline="\n").write("\n".join(l for l in p.stdout.splitlines() if keep.search(l)) + "\n")
