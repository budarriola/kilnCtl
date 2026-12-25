#!/usr/bin/env python3
"""Row-by-row comparison of two standard-harness outputs (sim_at_e3q / sim_at_m1 / sim_tube_study) of the AT-HEADROOM P4 reach study, plus the gate lines (FAIL ...) that differ.
  python cmp_std.py REF.txt NEW.txt [--tsv OUT.tsv] [--gates]
A row = '  T_test X (T* Y, true hold max Z) dwell N s K_i err A w_i err B' + the 'name: ticks=... state= flags=' line; the HRC FIRE line just above it (n x 10 s = fire window). Changed = T_test moved > 0.5 C, or state / flags, or K_i / w_i err moved > 0.005."""
import re, sys
def load(p):
    L = open(p, errors="replace").read().splitlines()
    rows = []; head = ""; pend = None
    for i, l in enumerate(L):
        f = re.search(r"HRC FIRE n=(\d+) zone (\d) level ([\d.]+) P ([\d.]+) thr ([\d.]+) (\w+)", l)
        if f: pend = (int(f.group(1)) * 10, float(f.group(3)), float(f.group(4)), float(f.group(5)))
        if re.match(r"^(-- |## |### |=== |PRESET)", l): head = l.strip()[:60]
        m = re.match(r"\s+T_test ([\d.nan]+) \(T\* ([\d.]+), true hold max ([\d.]+)\) dwell (\d+) s K_i err ([\d.nan]+) w_i err ([\d.nan]+)", l)
        if not m: continue
        r = dict(head=head, t=float(m.group(1)), hold=float(m.group(3)), dwell=int(m.group(4)), ki=float(m.group(5)), wi=float(m.group(6)), name="", flags="", state="", h="", fire=pend, reason="")
        pend = None
        for j in range(i + 1, min(i + 4, len(L))):
            mm = re.match(r"\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9A-Fa-f]+) .*?reason=\"([^\"]{0,60})", L[j])
            if mm: r.update(name=mm.group(1), h=mm.group(3), state=mm.group(4), flags=mm.group(5), reason=mm.group(6)); break
        rows.append(r)
    return rows, L
def hm(s): return "%d h %02d min" % (s // 3600, s % 3600 // 60)
def fails(L):
    return [re.sub(r"\s+", " ", l.strip()) for l in L if re.match(r"\s+FAIL ", l)] + [l.strip() for l in L if re.search(r"verdict: |checks passed|harness checks", l)]
if __name__ == "__main__":
    b, LB = load(sys.argv[1]); a, LA = load(sys.argv[2])
    out = open(sys.argv[sys.argv.index("--tsv") + 1], "w", newline="\n") if "--tsv" in sys.argv else None
    print("rows ref %d new %d; rows with an HRC FIRE in new: %d" % (len(b), len(a), sum(1 for r in a if r["fire"])))
    n = 0
    for k in range(min(len(a), len(b))):
        r0, r1 = b[k], a[k]
        nan0, nan1 = r0["t"] != r0["t"], r1["t"] != r1["t"]
        mv = nan0 != nan1 or (not nan0 and abs(r1["t"] - r0["t"]) > 0.5) or (r0["flags"], r0["state"]) != (r1["flags"], r1["state"]) or (not nan0 and not nan1 and (abs(r1["ki"] - r0["ki"]) > 0.005 or abs(r1["wi"] - r0["wi"]) > 0.005))
        if not mv: continue
        n += 1; f = r1["fire"]
        line = "%s | %s | ref T %.1f %s st%s %s h Ki %.3f wi %.3f | new T %.1f %s st%s %s h Ki %.3f wi %.3f | fire %s" % (r1["head"], r1["name"], r0["t"], r0["flags"], r0["state"], r0["h"], r0["ki"], r0["wi"], r1["t"], r1["flags"], r1["state"], r1["h"], r1["ki"], r1["wi"],
              ("%s lvl %.1f P %.3f thr %.2f" % (hm(f[0]), f[1], f[2], f[3])) if f else "-")
        print(line)
        if out: out.write(line + "\n")
    print("changed rows:", n)
    if "--gates" in sys.argv:
        sa, sb = set(fails(LA)), set(fails(LB))
        for x in sorted(sa - sb): print("GATE NEW :", x[:230])
        for x in sorted(sb - sa): print("GATE GONE:", x[:230])
