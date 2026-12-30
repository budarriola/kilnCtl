#!/usr/bin/env python3
"""TCGAP mechanism trace: ownerkiln3 cone 6, a dropout of D seconds on zone ZN (default 1 = middle) at true 1100 C (last 100 C of the plan), against the same firing without it.
usage: tg_trace.py <exe> <gains dir> <dur_s> [TG_MODE] [zone]   prints, per minute from 5 minutes before to 30 minutes after the end of the dropout: per zone duty, PID integral, ride-through flag, lead back-off, commanded setpoint, true temperature."""
import sys, os, re, subprocess, tempfile, shutil
ZN = sys.argv[5] if len(sys.argv) > 5 else '1'
exe, G, dur = os.path.abspath(sys.argv[1]), os.path.abspath(sys.argv[2]), int(sys.argv[3]); mode = sys.argv[4] if len(sys.argv) > 4 else '0'
base = dict(os.environ, RX_QUIET='1', RX_PROF='15', KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60', RX_VARIANT='5', RX_FILE=os.path.join(G, 'L.txt'), TG_MODE=mode)
def run(extra):
    cwd = tempfile.mkdtemp(prefix='tr_')
    try: return subprocess.run([exe], env=dict(base, **extra), cwd=cwd, capture_output=True, text=True, errors='replace').stdout
    finally: shutil.rmtree(cwd, ignore_errors=True)
o = run(dict(RX_FAULT='open', RX_FAULT_DUR=str(dur), RX_FAULT_ZONE=ZN, RX_FAULT_AT=os.environ.get('TG_AT', '1100'), TG_TR='0,0'))
t0 = float(re.search(r'FAULT injected at (\d+) s', o).group(1))
a, b = int(t0 - 300), int(t0 + dur + 1800)
rows = {}
for tag, ex in (('base', {}), ('drop', dict(RX_FAULT='open', RX_FAULT_DUR=str(dur), RX_FAULT_ZONE=ZN, RX_FAULT_AT=os.environ.get('TG_AT', '1100')))):
    out = run(dict(ex, TG_TR='%d,%d' % (a, b)))
    for l in out.splitlines():
        m = re.match(r'TGTR t=(\d+) z(\d) rt (\d) duty (\S+) pid (\S+) int (\S+) bo (\S+) cmd (\S+) act (\S+) S (\S+)', l)
        if m and int(m.group(1)) % 60 == 0: rows.setdefault((tag, int(m.group(1))), {})[int(m.group(2))] = m.groups()[2:]
    print(tag, re.search(r'^RESULT.*', out, re.M).group(0)[:160])
print('dropout starts t=%d s, lasts %d s, mode %s. columns per zone: rt duty/int(k)/bo/cmd/S' % (t0, dur, mode))
for (tag, t) in sorted(rows, key=lambda k: (k[1], k[0])):
    z = rows[(tag, t)]
    print('%+5d min %-4s ' % ((t - t0) // 60, tag) + ' | '.join('z%d %s %s/%.0fk/%s/%s/%s' % (i, z[i][0], z[i][1], float(z[i][3]) / 1000, z[i][4], z[i][5], z[i][7]) for i in sorted(z)))
