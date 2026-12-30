#!/usr/bin/env python3
"""Compare a standard-harness output (sim_at_e3q / sim_at_m1 / sim_tube_study) against base, row by row (AT-HEADROOM P3b/P4).
  python an_std.py BASE.txt NEW.txt [--tsv OUT.tsv]
A row = a '  T_test X (T* Y, true hold max Z) dwell N s' line and the 'name: ticks=... state= flags=' line after it (the HRC FIRE line, if any, is just above).
Prints rows whose T_test moved by more than 0.5 C, or whose state/flags differ; fire time = n x 10 s (n = HRC FIRE sample count)."""
import re, sys
def load(p):
    L = open(p, errors="replace").read().splitlines()
    rows = []; head = ""; pend = None
    for i, l in enumerate(L):
        fm0 = re.search(r"HRC FIRE n=(\d+) zone (\d) level ([\d.]+) P ([\d.]+) thr ([\d.]+) (\w+)", l)
        if fm0: pend = (int(fm0.group(1)) * 10, float(fm0.group(3)), float(fm0.group(4)), float(fm0.group(5)), fm0.group(6))
        if re.match(r"^(-- |## |### |=== |PRESET)", l): head = l.strip()[:80]
        m = re.match(r"\s+T_test ([\d.nan]+) \(T\* ([\d.]+), true hold max ([\d.]+)\) dwell (\d+) s", l)
        if not m: continue
        r = dict(i=i, head=head, t=float(m.group(1)), hold=float(m.group(3)), dwell=int(m.group(4)), name="", flags="", state="", h="", fire=None)
        r["fire"] = pend; pend = None
        for j in range(i + 1, min(i + 4, len(L))):
            mm = re.match(r"\s+(\S+): ticks=(\d+) \(([\d.]+) h\) state=(\d+) flags=(0x[0-9A-Fa-f]+) .*?reason=\"([^\"]{0,70})", L[j])
            if mm: r.update(name=mm.group(1), h=mm.group(3), state=mm.group(4), flags=mm.group(5), reason=mm.group(6)); break
        rows.append(r)
    return rows
def hm(s): return "%d h %02d min" % (s // 3600, s % 3600 // 60)
if __name__ == "__main__":
    b = load(sys.argv[1]); a = load(sys.argv[2])
    out = open(sys.argv[sys.argv.index("--tsv") + 1], "w", newline="\n") if "--tsv" in sys.argv else None
    print("rows base %d new %d" % (len(b), len(a)))
    fired = sum(1 for r in a if r["fire"]); n = 0
    print("rows with an HRC FIRE line:", fired)
    for k in range(min(len(a), len(b))):
        r0, r1 = b[k], a[k]
        nan0, nan1 = r0["t"] != r0["t"], r1["t"] != r1["t"]
        moved = nan0 != nan1 or (not nan0 and abs(r1["t"] - r0["t"]) > 0.5)
        if not (moved or (r0["flags"], r0["state"]) != (r1["flags"], r1["state"])): continue
        n += 1
        f = r1["fire"]
        line = "%s | %s | base T %.1f hold %.3f %s st%s %s %s h | new T %.1f hold %.3f st%s %s %s h | fire %s" % (r1["head"], r1["name"], r0["t"], r0["hold"], r0["flags"], r0["state"], r0["reason"][:35] if "reason" in r0 else "", r0["h"], r1["t"], r1["hold"], r1["state"], r1["flags"], r1["h"],
              ("%s lvl %.1f P %.3f thr %.2f" % (hm(f[0]), f[1], f[2], f[3])) if f else "-")
        print(line)
        if out: out.write(line + "\n")
    print("changed rows:", n)
