#!/usr/bin/env python3
"""Baseline against prototype rows (same levels, brackets, seeds). usage: at3_cmp_proto.py base.jsonl proto.jsonl ..."""
import json, sys, collections
def load(p): return {(r["level"], r["bracket"], r["seed"]): r for r in map(json.loads, open(p)) if r["mode"] == "cold"}
base = load(sys.argv[1])
ok = lambda r: r["class"] in ("result", "saveable on request")
for p in sys.argv[2:]:
    pr = load(p)
    keys = [k for k in pr if k in base]
    print("==", p, "rows", len(keys))
    print("| level | saveable base | saveable proto | hours base (saveable) | hours proto (saveable) | rows with a changed class |")
    print("|---|---|---|---|---|---|")
    for lv in ["default", "010", "06", "04", "1", "5", "6", "8", "10"]:
        ks = [k for k in keys if k[0] == lv]
        if not ks: continue
        b = [base[k] for k in ks]; q = [pr[k] for k in ks]
        hb = [r["hours"] for r in b if ok(r)]; hq = [r["hours"] for r in q if ok(r)]
        ch = sum(1 for k in ks if base[k]["class"] != pr[k]["class"])
        print("| %s | %d of %d | %d of %d | %s | %s | %d |" % (lv, sum(ok(r) for r in b), len(b), sum(ok(r) for r in q), len(q),
              "%.1f to %.1f (mean %.1f)" % (min(hb), max(hb), sum(hb) / len(hb)) if hb else "-", "%.1f to %.1f (mean %.1f)" % (min(hq), max(hq), sum(hq) / len(hq)) if hq else "-", ch))
    tb = sum(ok(base[k]) for k in keys); tq = sum(ok(pr[k]) for k in keys)
    hb = [base[k]["hours"] for k in keys]; hq = [pr[k]["hours"] for k in keys]
    print("total saveable %d -> %d of %d; mean hours over all rows %.2f -> %.2f; DWELL_LAST_HOUR in %d proto rows" % (tb, tq, len(keys), sum(hb) / len(hb), sum(hq) / len(hq), sum(1 for k in keys if "dwell_last_hour" in str(pr[k].get("flag_names")))))
