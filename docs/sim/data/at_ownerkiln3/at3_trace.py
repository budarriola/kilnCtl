#!/usr/bin/env python3
"""Per-zone duty trend in the dwell (last 60 min, percent per 2 h of the window mean, as ATPLAN_SOAK table 4) for chosen autotune rows. usage: at3_trace.py <exe_dir> <out.json> level:bracket:seed ..."""
import sys, json, re
sys.argv_save = sys.argv
import importlib.util, os
HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("at3_run", os.path.join(HERE, "at3_run.py")); A = importlib.util.module_from_spec(spec); spec.loader.exec_module(A)
def trend(rows, mins=(60, 90, 120, 150, 180, 210, 240)):
    dw = [r for r in rows if r[1] == 4]
    if not dw: return None
    d0 = dw[0][0]; res = []
    for m in mins:
        t1 = d0 + m * 60; win = [r for r in dw if t1 - 3600 <= r[0] < t1]
        if len(win) < 100: res.append((m, None)); continue
        out = []
        for z in range(3):
            xs = [(r[0] - win[0][0]) / 3600.0 for r in win]; ys = [r[4][z] for r in win]; n = len(xs); mx = sum(xs) / n; my = sum(ys) / n
            sl = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sum((x - mx) ** 2 for x in xs); out.append((round(my, 3), round(sl * 2 / my * 100, 1) if my > 0 else None))
        res.append((m, out))
    return dict(dwell_start_s=d0, trend=res)
if __name__ == "__main__":
    exe = os.path.join(sys.argv[1], "kilnctl_host_tests_sim_tube_study.exe"); out = {}
    for spec_ in sys.argv[3:]:
        lv, br, sd = spec_.split(":")
        o = A.sh(exe, A.at_env(lv, br, int(sd), "cold", {}))
        rows = [(int(g[0]), int(g[1]), [float(x) for x in g[3:6]], [float(x) for x in g[6:9]], [float(x) for x in g[9:12]]) for g in (m.groups() for m in A.TL.finditer(o))]
        s = A.summarize(o); out[spec_] = dict(cls=s["class"], hours=s.get("hours"), reason=s.get("reason"), trend=trend(rows))
        print(spec_, s["class"], s.get("hours"), json.dumps(out[spec_]["trend"]), flush=True)
    json.dump(out, open(sys.argv[2], "w"), indent=1)
