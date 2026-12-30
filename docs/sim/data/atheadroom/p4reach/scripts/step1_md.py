#!/usr/bin/env python3
"""Markdown table of step 1 with the groups: C = base stores a result (accept-ok, soaked, dwell measured; own rows: saveable) within 25 C of min(stated, T*) and is not a weak-element preset;
W = weak-element presets (big_uncoupled, big_underpowered_top); N = every other row. Prints the gap."""
import sys, re, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import step1
rows = step1.all_rows(sys.argv[1])
seen = set(); tab = []
for r in rows:
    name = r["row"].split("|")[-1].split("#")[0].strip()
    if r.get("none"): tab.append(("N", r["row"], None, r)); continue
    key = (r["src"], name, round(r["T"], 1), round(r["P"], 4), r["ttest"])
    if r["src"] != "own" and key in seen: continue
    seen.add(key)
    weak = name.startswith("big_uncoupled") or name.startswith("big_underpowered_top")
    ts = r["tstar"] if r["tstar"] == r["tstar"] else r["Tst"]
    near = r["ttest"] == r["ttest"] and r["ttest"] >= min(r["Tst"], ts) - 25.0
    g = "W" if weak else ("C" if (r["stored"] and near) else "N")
    tab.append((g, r["row"], name, r))
out = ["| group | row | T at event (C) | stated (C) | P | nn | dP/dT (/C) | P_reach (cautious / plain) | fire window | base T_test (C) | base stored | base end |", "|---|---|---|---|---|---|---|---|---|---|---|---|"]
def hm(h): m = int(round(h * 60)); return "%d h %02d min" % (m // 60, m % 60)
for g, row, name, r in sorted(tab, key=lambda t: (t[0], -(t[3].get("Pr_lcb", 0)))):
    if r.get("none"): out.append("| %s | %s | P never at 0.80 for 10 min | %.1f | - | - | - | - | - | %.1f | %s | %s |" % (g, row, r["Tst"], r["ttest"], "yes" if r["stored"] else "no", hm(r["end_h"]) if r["end_h"] == r["end_h"] else "?")); continue
    out.append("| %s | %s | %.1f | %.1f | %.4f | %d | %.6f | %.3f / %.3f | %s | %.1f | %s | %s |" % (g, row.replace("|", "/"), r["T"], r["Tst"], r["P"], r["nn"], r["slope"], r["Pr_lcb"], r["Pr_plain"], hm(r["fire_h"]), r["ttest"], "yes" if r["stored"] else "no", hm(r["end_h"]) if r["end_h"] == r["end_h"] else "?"))
print("\n".join(out))
import collections
g = collections.defaultdict(list)
for gr, row, name, r in tab:
    if not r.get("none"): g[gr].append((r["Pr_lcb"], row))
for k in "CWN": 
    v = sorted(g[k]); print("\n%s: n=%d min %.4f (%s) max %.4f (%s)" % (k, len(v), v[0][0], v[0][1][:40], v[-1][0], v[-1][1][:40])) if v else None
