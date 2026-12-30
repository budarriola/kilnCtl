import sys, os, json, time
from atlib import *
import fire as F
WORK = 'C:/wt/atok2_scratch/work'; os.makedirs(WORK, exist_ok=True)
def evaluate(exe, bracket, level, var, extra, tag, firing=True, fire_exe=None):
    o = run(exe, bracket, level, var, extra); p = parse(o); s = settle_summary(o)
    ph = re.search(r"phases: (.*)", o)
    d = {"tag": tag, "bracket": bracket, "level": level, "var": var, "state": p.get("state"), "hours": p.get("hours"), "ttest": p.get("ttest"), "dwell_s": p.get("dwell_s"),
         "reason": (p.get("reason") or "")[:70], "kinds": "".join(x[2] for x in p.get("zones", [])), "flags": p.get("flags"), "trips": p.get("trips"),
         "settle_h": s and round(s["len_h"], 2), "kpti": [(x[7], x[8]) for x in p.get("zones", [])], "K": [x[4] for x in p.get("zones", [])]}
    m = re.search(r"SETTLE@(\d+)s DWELL@(\d+)s", ph.group(1)) if ph else None
    d["settle_s"] = int(m.group(2)) - int(m.group(1)) if m else None
    gm = re.search(r"RXGAINS (\w+)", o); d["gains"] = gm.group(1) if gm else None
    if firing and d["kinds"] and set(d["kinds"]) <= set("123"):
        d["fire"] = F.fire_from_autotune(fire_exe or exe, o, bracket, tag.replace('/', '_'), WORK)
    return d
def fmt(d):
    f = d.get("fire") or {}
    def fr(k):
        x = f.get(k)
        if not x: return "-"
        if "cone" not in x: return str(x)[:30]
        return "%s %.1fh %+.2f/%+.2f/%+.2f t%d" % ("ok" if x["fin"] else ("FAULT" if x["fault"] else "unf"), x["hours"], *x["cone"], x["trips"])
    return "%-14s %s %-7s %-4s %s %5.2fh T%s dwell %5ss settle %ss kinds %s %s | c04 %s | c6 %s" % (d["tag"], d["bracket"], d["level"], d["var"], d["state"], d["hours"] or 0, d["ttest"], d["dwell_s"], d["settle_s"], d["kinds"], d["reason"][:40], fr("c04"), fr("c6"))
if __name__ == "__main__":
    t = time.time(); d = evaluate(sys.argv[1], 'nom', 'default', 'v0', {"KILN_ATOK_BAND": "3.0"}, "band3"); print(fmt(d), time.time() - t)
