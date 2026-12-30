#!/usr/bin/env python3
"""ownerkiln 3-zone rows of AT-HEADROOM P4 reach: per config, bracket, sensors, level: HR-C fire window / level, end state, time, kinds, flags, saveable, plus the cone 6 firing line.
  python own_table.py ROWS_ROOT CONFIG[,CONFIG...] [--cts on,off] [--levels cone6,default]"""
import os, re, sys
root = sys.argv[1]; cfgs = sys.argv[2].split(",")
cts = sys.argv[sys.argv.index("--cts") + 1].split(",") if "--cts" in sys.argv else ["on", "off"]
def hm(m): return "%d h %02d min" % (m // 60, m % 60)
for br in ("low", "nom", "high", "asrun"):
    for ct in cts:
        for lv in ("cone6", "default"):
            for c in cfgs:
                d = os.path.join(root, c, "raw_%s_ct%s_z3" % (br, ct))
                f = os.path.join(d, "at_%s_ct%s_%s_relay.txt" % (br, ct, lv))
                if not os.path.exists(f): print(c, br, ct, lv, "missing"); continue
                t = open(f, errors="replace").read()
                fire = re.search(r"HRC FIRE n=(\d+) zone (\d) level ([\d.]+) P ([\d.]+) thr ([\d.]+)", t)
                summ = [s for s in open(os.path.join(d, "rows_summary.txt")).read().splitlines() if "AUTOTUNE" in s and ("cone 6 level" if lv == "cone6" else "default level") in s]
                s = summ[0] if summ else ""
                st = re.search(r"\| (NOT DONE|DONE), (\d+) h (\d+) min, T_test ([\d.nan]+) C", s)
                kinds = re.search(r"kinds returned (\S+)", s); sv = re.search(r"storable: (.*)$", s); fl = re.search(r"run flags (0x\w+) \[([^\]]*)\]", s)
                fi = [x for x in open(os.path.join(d, "rows_summary.txt")).read().splitlines() if "FIRING" in x and "AUTOTUNE" not in x]
                fire_s = "%s lvl %.1f P %.3f thr %.2f" % (hm(int(int(fire.group(1)) * 10 / 60)), float(fire.group(3)), float(fire.group(4)), float(fire.group(5))) if fire else "-"
                print("%s | %s ct%s %s | fire %s | %s | kinds %s | flags %s %s | saveable %s" % (c, br, ct, lv, fire_s, ("%s %s h %s min T_test %s" % (st.group(1), st.group(2), st.group(3), st.group(4))) if st else "?", kinds.group(1) if kinds else "?",
                      fl.group(1) if fl else "?", fl.group(2) if fl else "", sv.group(1).strip() if sv else "?"))
