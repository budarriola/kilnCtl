import sys, json
from atlib import *
exe = sys.argv[1]
cfgs = {
 "base": {}, "band2": {"KILN_ATOK_BAND": "2.0"}, "band2.5": {"KILN_ATOK_BAND": "2.5"}, "band3": {"KILN_ATOK_BAND": "3.0"},
 "ti1800": {"KILN_ATOK_TI": "1800"}, "ti1200": {"KILN_ATOK_TI": "1200"}, "ti600": {"KILN_ATOK_TI": "600"},
 "off1.5": {"KILN_OK2_OFFADD": "0,1.5,0"}, "off1.0": {"KILN_OK2_OFFADD": "0,1.0,0"},
}
def f(c):
    o = run(exe, "nom", "default", "v0", cfgs[c]); p = parse(o); p["cfg"] = c; p["settle"] = settle_summary(o); return p
res = pmap(f, list(cfgs))
for p in res:
    s = p["settle"]
    print(p["cfg"], p.get("state"), "%.2fh" % p.get("hours", 0), "dwell %ds" % p.get("dwell_s", 0), "kinds", "".join(x[2] for x in p.get("zones", [])), (p.get("reason") or "")[:50], "| settle %.2fh" % (s["len_h"] if s else 0), "allin", s and s["first_all_in_h"])
