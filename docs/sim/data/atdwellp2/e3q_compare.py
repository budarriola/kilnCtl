#!/usr/bin/env python3
"""ATDWELL-P2 / ATLOWLVL: compare two outputs of kilnctl_host_tests_sim_at_e3q.exe run by run (host simulation only).
usage: e3q_compare.py base.txt candidate.txt
A run line looks like `  <preset>: ticks=N (H h) state=S flags=0x... cp_tick=...`; runs are matched in order. Prints the verdict lines of both,
the runs whose length, state or flags differ, the flag bits that differ, and the changes per preset."""
import re, sys, collections
RUN = re.compile(r"^\s+(\w+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9a-fA-F]+)")
def load(p):
    runs, verdict = [], []
    for l in open(p, errors="replace"):
        m = RUN.match(l)
        if m: runs.append((m.group(1), int(m.group(2)), float(m.group(3)), int(m.group(4)), int(m.group(5), 16)))
        if "E3Q verdict" in l: verdict.append(l.strip())
    return runs, verdict
b, vb = load(sys.argv[1]); c, vc = load(sys.argv[2])
print("base verdict:", vb); print("candidate verdict:", vc)
print("run lines compared: %d (base %d, candidate %d)" % (min(len(b), len(c)), len(b), len(c)))
ch = [(i, b[i], c[i]) for i in range(min(len(b), len(c))) if b[i] != c[i]]
hrs = [(x[2][2] - x[1][2]) for x in ch]
print("runs with a changed length, state or flags: %d; longer %d, shorter %d; best %.2f h, worst %.2f h" % (len(ch), sum(h > 0.005 for h in hrs), sum(h < -0.005 for h in hrs), min(hrs, default=0), max(hrs, default=0)))
print("state changes:", [(x[1][0], x[1][3], x[2][3]) for x in ch if x[1][3] != x[2][3]])
x = collections.Counter(hex(x[1][4] ^ x[2][4]) for x in ch if x[1][4] != x[2][4]); print("flag bits that differ (xor mask: runs):", dict(x))
pp = collections.OrderedDict()
for i, rb, rc in ch: pp.setdefault(rb[0], []).append(rc[2] - rb[2])
print("per preset (changed runs):", "; ".join("%s n=%d %+.2f h" % (k, len(v), sum(v) / len(v)) for k, v in pp.items()))
