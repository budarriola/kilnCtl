#!/usr/bin/env python3
"""Compare sim_at_e3q outputs line by line (the runs are deterministic and in the same order). usage: e3q_cmp.py BASE.txt CAND.txt
A run line looks like '  name: ticks=N (H h) state=S flags=0x.. ... phases(...) a/b/c/d/e/f/g reason="..."'."""
import re, sys, statistics as st
def parse(p):
    out = []
    for l in open(p, errors="replace"):
        m = re.match(r"\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9A-Fa-f]+).*?phases\(.*?\) ([\d/]+) reason=\"(.*?)(\"|$)", l)
        if m:
            ph = [int(x) for x in m.group(6).split("/")]
            out.append(dict(name=m.group(1), h=float(m.group(3)), state=int(m.group(4)), flags=int(m.group(5), 16), dwell_s=(ph[5] - ph[4]) if len(ph) >= 6 else 0, reason=m.group(7)))
    return out
B, C = parse(sys.argv[1]), parse(sys.argv[2])
v = [l for l in open(sys.argv[2], errors="replace") if "E3Q verdict" in l]
print("candidate verdict line:", v[0].strip() if v else "none (run did not finish)")
n = min(len(B), len(C)); print("run lines compared: %d (base %d, candidate %d)" % (n, len(B), len(C)))
if n == 0: sys.exit()
dh = [C[i]["h"] - B[i]["h"] for i in range(n)]
ok = lambda r: r["state"] == 5
changed = [i for i in range(n) if abs(dh[i]) > 0.005 or C[i]["state"] != B[i]["state"] or C[i]["flags"] != B[i]["flags"]]
print("runs with a changed length, state or flags: %d; mean change over ALL runs %+.3f h; mean over changed runs %+.2f h; longer %d, shorter %d; best %+.2f h, worst %+.2f h" % (
    len(changed), st.mean(dh), st.mean([dh[i] for i in changed]) if changed else 0, sum(1 for x in dh if x > 0.005), sum(1 for x in dh if x < -0.005), min(dh), max(dh)))
ns = [(B[i]["name"], B[i]["state"], C[i]["state"]) for i in range(n) if B[i]["state"] != C[i]["state"]]
print("state changes (name, base state, candidate state; 5 = DONE, 6 = aborted): %d" % len(ns), ns[:10])
fl = {}
for i in range(n):
    x = B[i]["flags"] ^ C[i]["flags"]
    if x: fl[x] = fl.get(x, 0) + 1
print("flag bits that differ (xor mask: runs):", {hex(k): v for k, v in sorted(fl.items())})
by = {}
for i in changed: by.setdefault(C[i]["name"], []).append(dh[i])
print("per preset (changed runs): " + "; ".join("%s n=%d %+.2f h" % (k, len(x), st.mean(x)) for k, x in sorted(by.items(), key=lambda kv: st.mean(kv[1]))[:40]))
