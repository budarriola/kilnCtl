"""G1NOCT: print the zone traces of a KILN_TUBE_DUMP raw file around the guard 1 trip. usage: g1noct_trace.py raw.txt t0 t1 step"""
import re, sys
txt = open(sys.argv[1], errors="replace").read()
t0, t1, step = float(sys.argv[2]), float(sys.argv[3]), int(sys.argv[4])
# split into firing blocks: a new block starts when t decreases
rows = []
for m in re.finditer(r"dump t=(\d+) sp ([\d.-]+) \| raw (\S+) (\S+) (\S+) \| lead \S+ \S+ \S+ \| rd (\S+) (\S+) (\S+) \| duty (\S+) (\S+) (\S+) \|", txt):
    rows.append([float(x) for x in m.groups()])
blocks, cur, last = [], [], -1
for r in rows:
    if r[0] < last: blocks.append(cur); cur = []
    cur.append(r); last = r[0]
blocks.append(cur)
print("blocks", len(blocks), [ (b[0][0], b[-1][0]) for b in blocks])
for bi, b in enumerate(blocks):
    sel = [r for r in b if t0 <= r[0] <= t1 and int(r[0]) % step == 0]
    if not sel: continue
    print("block", bi)
    print("   t      sp     rd0     rd1     rd2    duty0 duty1 duty2   raw2")
    for r in sel: print("%6d %7.1f %7.1f %7.1f %7.1f  %.2f  %.2f  %.2f  %7.1f" % (r[0], r[1], r[5], r[6], r[7], r[8], r[9], r[10], r[4]))
