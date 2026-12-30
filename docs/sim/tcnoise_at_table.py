"""Summarise the autotune rows (ownerkiln_rows.py output .out files) of the TCNOISE study: one line per file and level: result kinds, run length, guard trip, gains per zone (bottom;mid;top)."""
import sys, re, os
for f in sys.argv[1:]:
    for l in open(f):
        lvl = 'cone6  ' if 'cone 6 level' in l else 'default'
        if 'SHADOW' in l or 'AUTOTUNE' not in l: continue
        k = re.search(r'kinds returned (\S+)', l); g = re.search(r'guard trip: (.*?); results', l); r = re.search(r'gains computed Kp/Ti: (.*?); storable: (.*?)(?:\||$)', l)
        e = re.search(r'(DONE|NOT DONE), ([^,]*), T_test (\S+) C', l); fl = re.search(r'reason "([^"]{0,60})', l)
        print('%-22s %s kinds %-26s %s %-12s T_test %-4s trip %-8s gains %-45s storable %s' % (os.path.basename(f)[:-4], lvl, k.group(1) if k else (re.search(r'results: ([^;]*)', l).group(1)[:26] if re.search(r'results: ([^;]*)', l) else '-'),
              e.group(1) if e else '-', e.group(2) if e else '', e.group(3) if e else '', ('none' if g and g.group(1) == 'none' else (g.group(1)[:40] if g else '?')), r.group(1) if r else '-', r.group(2).strip() if r else '-'))
