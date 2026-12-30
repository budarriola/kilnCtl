#!/usr/bin/env python3
"""Collect the ownerkiln rows of ATSETTLE modes into a CSV: settle / dwell / end of run, T_test, peak, flags, kinds, gains, storable, the ATSET entry line, the firing cone error and trips.
usage: atsettle_table.py <okdir> <out.csv> mode1 mode2 ...   (okdir has m<mode>_<bracket>_<ct>/ from run_ok_matrix.sh)"""
import csv, glob, os, re, sys
d, out = sys.argv[1], sys.argv[2]
rows = []
for m in sys.argv[3:]:
    for sub in sorted(glob.glob(os.path.join(d, "m%s_*_*" % m))):
        if not os.path.isdir(sub): continue
        _, br, ct = os.path.basename(sub).split("_", 2)
        rs = os.path.join(sub, "rows_summary.txt")
        if not os.path.exists(rs): continue
        info = {}
        for f in glob.glob(os.path.join(sub, "at_*_relay.txt")):
            lvl = "cone6" if "cone6" in f else "default"
            t = open(f, errors="replace").read()
            p = re.search(r"phases: RAMP@\d+s HOLD@(\d+)s CLIMB@(\d+)s SETTLE@(\d+)s DWELL@(\d+)s", t)
            e = re.search(r"ATSET enter settle (\d+) level ([\d.]+) off ([-\d.]+) slope ([\d.]+)", t)
            tr = re.findall(r"ATSET t (\d+) \|(.*)", t)
            ee = []
            for n, rest in tr:
                ee.append((int(n), [float(x) for x in re.findall(r"e (-?[\d.]+)", rest)]))
            pk = max((max(v) for n, v in ee), default=float("nan"))
            info[lvl] = dict(settle_s=(int(p.group(4)) - int(p.group(3))) if p else "", enter=("%s/%s/%s" % (e.group(1), e.group(2), e.group(3))) if e else "", over_max=pk)
        for l in open(rs, errors="replace").read().splitlines():
            if not l.strip(): continue
            parts = l.split(" | ")
            kind = parts[4] if len(parts) > 4 else "?"
            lvl = "cone6" if "cone 6 level" in kind else ("default" if "default level" in kind else "")
            t = re.search(r"(DONE|ABORTED|FAULTED|finished|ended unfinished|FAULTED and aborted|START REFUSED)[^,]*, (\d+) h (\d+) min", l)
            tt = re.search(r"T_test ([\d.]+|nan) C", l)
            pk = re.search(r"peak \(hottest sensor\) ([\d.]+) C", l)
            fl = re.search(r"run flags (0x\w+) \[([^\]]*)\]", l)
            ks = re.search(r"result kinds returned ([A-Z/]+)", l)
            ga = re.search(r"gains computed Kp/Ti: ([^;]*(?:;[^;]*){0,2}); storable: ([\w ]+)", l)
            cone = re.search(r"cone error bottom/mid/top ([-+\d. /]+),", l)
            i = info.get(lvl, {}) if kind.startswith("AUTOTUNE") else {}
            rows.append(dict(mode=m, bracket=br, ct=ct, row=kind[:60], _line=l[100:600].replace('  ',' '), settle_h=round(i["settle_s"] / 3600, 2) if i.get("settle_s") != "" and i else "",
                             enter=i.get("enter", ""), end_min=(int(t.group(2)) * 60 + int(t.group(3))) if t else "", state=t.group(1) if t else "", T_test=tt.group(1) if tt else "", peak=pk.group(1) if pk else "",
                             flags=("%s [%s]" % (fl.group(1), fl.group(2))) if fl else "", kinds=ks.group(1) if ks else "", gains=ga.group(1) if ga else "", storable=ga.group(2) if ga else "",
                             cone=cone.group(1).strip() if cone else "", trips=("trips 0" if "trips 0" in l else ("trips>0" if "trips " in l else ""))))
seen = set(); ded = []
for r in rows:
    k = (r['mode'], r['bracket'], r['ct'], r['_line'])
    if k not in seen: seen.add(k); ded.append(r)
for r in ded: r.pop('_line')
w = csv.DictWriter(open(out, "w", newline=""), list(ded[0].keys())); w.writeheader(); w.writerows(ded); print(len(ded), "rows")
