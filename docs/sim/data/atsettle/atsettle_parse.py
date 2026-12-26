#!/usr/bin/env python3
"""Parse the kept lines of cphold_sweep.py into one CSV row per (tag, preset, seed): hold time, run time, state, flags, T_test, dwell, K_i, w_i, kinds,
the checkpoint hold duties, and the closed-loop fire line (M1 over / under / reach / settle / trips). Per preset the E3y line gives the cone excess.
    python cphold_parse.py <dir> <out.csv> [tag-prefix]"""
import csv, glob, os, re, sys
d, out = sys.argv[1], sys.argv[2]
pref = sys.argv[3] if len(sys.argv) > 3 else ""
rows = []; presets = []
for f in sorted(glob.glob(os.path.join(d, pref + "*.txt"))):
    tag, preset = os.path.basename(f)[:-4].split("__", 1)
    L = open(f).read().splitlines()
    last_cph = None; cur_cph = None; seen = set(); run = {}; verdict = ""; exitc = ""
    fails = [l.strip() for l in L if l.strip().startswith("FAIL")]
    for l in L:
        if l.startswith("ATSET enter"):
            m = re.match(r"ATSET enter settle (\d+) level ([\d.]+) off ([-\d.]+) slope ([\d.]+)", l)
            last_cph = (int(m.group(1)), 0, [m.group(2)], [m.group(3)])
        elif "phases(ramp" in l:
            mm = re.search(r"preset_ph|phases\(ramp/hold/climb/settle/dwell/relay/end\) (\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)/(\d+)", l)
            ph = [int(x) for x in mm.groups()] if mm and mm.group(1) else None
            cur_cph, last_cph = last_cph, None
            cur_ph = ph
        else:
            m = re.match(r"\s+E3Q run (\S+) seed (\d+): state (\d+) flags (0x\w+) ticks (\d+) .*?T_test ([\d.]+|nan) .*?dwell (\d+) s K_i ([-\d.nae]+) w_i ([-\d.nae]+) kinds (\S+) reason \"([^\"]*)\"", l)
            if m and m.group(1) == preset and m.group(2) not in seen:
                seen.add(m.group(2)); sd = m.group(2)
                c = cur_cph or (0, -1, [], [])
                ph = cur_ph if 'cur_ph' in dir() and cur_ph else None
                run[sd] = dict(tag=tag, preset=preset, seed=sd, state=m.group(3), flags=m.group(4), run_s=int(m.group(5)), T_test=m.group(6), dwell_s=m.group(7), K_i=m.group(8), w_i=m.group(9), kinds=m.group(10),
                               enter_n=c[0], lvl="/".join(c[2]), off="/".join(c[3]), settle_s=(ph[4]-ph[3]) if ph else "",  reason=m.group(11)[:60])
                continue
            m = re.match(r"\s+E3Q fire (\S+) seed (\d+) T_test ([\d.]+): M1 over ([-\d.]+) under ([-\d.]+) spread ([-\d.]+) reach (\d) settle (\d+) s trips (\d+).*?\| ORACLE over ([-\d.]+) under ([-\d.]+)", l)
            if m and m.group(1) == preset and m.group(2) in run and "m1_over" not in run[m.group(2)]:
                r = run[m.group(2)]
                r.update(m1_over=m.group(4), m1_under=m.group(5), reach=m.group(7), fire_settle_s=m.group(8), trips=m.group(9), or_over=m.group(10), or_under=m.group(11))
        if l.startswith("E3Q verdict"): verdict = l
        if l.startswith("EXIT"): exitc = l
    for r in run.values(): r["exit"] = exitc; r["n_fail_lines"] = len(fails)
    rows.extend(run.values())
    for l in L:
        m = re.match(r"\s+E3Q E3y (\S+)\s+M1 \| ORACLE.*?cone hi ([-+\d.]+)\|([-+\d.]+) \(excess ([-+\d.]+)\) lo ([-+\d.]+)\|([-+\d.]+) \(shortfall ([-+\d.]+)\)", l)
        if m and m.group(1) == preset:
            presets.append(dict(tag=tag, preset=preset, cone_hi_m1=m.group(2), cone_hi_or=m.group(3), cone_hi_excess=m.group(4), cone_lo_m1=m.group(5), cone_lo_or=m.group(6), cone_lo_short=m.group(7), verdict=verdict[:70], fails="; ".join(fails)[:300]))
            break
    else:
        presets.append(dict(tag=tag, preset=preset, verdict=verdict[:70], fails="; ".join(fails)[:300]))
keys = ["tag", "preset", "seed", "state", "flags", "run_s", "enter_n", "lvl", "off", "settle_s", "T_test", "dwell_s", "K_i", "w_i", "kinds", "m1_over", "m1_under", "reach", "fire_settle_s", "trips", "or_over", "or_under", "reason", "exit", "n_fail_lines"]
w = csv.DictWriter(open(out, "w", newline=""), keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
pk = ["tag", "preset", "cone_hi_m1", "cone_hi_or", "cone_hi_excess", "cone_lo_m1", "cone_lo_or", "cone_lo_short", "verdict", "fails"]
w = csv.DictWriter(open(out.replace(".csv", "_presets.csv"), "w", newline=""), pk, extrasaction="ignore"); w.writeheader(); w.writerows(presets)
print(len(rows), "runs", len(presets), "presets")
