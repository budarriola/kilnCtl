import sys, json
from atlib import *
exe = sys.argv[1]; tag = sys.argv[2]
jobs = [(b, l, v) for b in ("nom", "low", "high", "asrun") for l in ("default", "cone6") for v in ("v0", "p98", "p102")]
def f(j):
    o = run(exe, *j); p = parse(o); p["settle"] = settle_summary(o); p["job"] = j; return p
res = pmap(f, jobs)
json.dump(res, open("../o/q1_%s.json" % tag, "w"), indent=0)
for p in res:
    s = p["settle"]; z = p.get("zones", [])
    print(p["job"], p.get("state"), "%.2fh" % p.get("hours", 0), "T%.0f" % p.get("ttest", 0), "dwell %ds" % p.get("dwell_s", 0), "kinds", "".join(x[2] for x in z), "|", (p.get("reason") or "")[:60],
          "| settle len %.2fh allin %s" % (s["len_h"], s["first_all_in_h"]) if s else "| no settle",
          "| out_h b/m/t %s %s %s end_off %s %s %s" % (s["bot"]["out_h"], s["mid"]["out_h"], s["top"]["out_h"], s["bot"]["end_off"], s["mid"]["end_off"], s["top"]["end_off"]) if s else "")
