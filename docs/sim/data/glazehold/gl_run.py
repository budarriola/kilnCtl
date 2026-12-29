#!/usr/bin/env python3
"""gl_run.py: GLAZEHOLD firings (host simulation only). Cone peak hold, then a drop and a second (glaze) hold, optionally a second climb.
usage: gl_run.py <exe> <out.csv> <jobs.txt> [workers]
job line (csv): plant,cone,hold1_min,drop_C,rate_C_h(0 = free fall),hold2_min[,climb_C][,ENV=V;ENV=V]
 plant: t2 (ownerkiln3 t1000 default_2 result, variation 1), ok3L, ok2, ok3p90, large, small, oz (one zone ok3)
 climb_C: after the second hold a 60 C/h climb of that many C and a 30 min hold (0/empty = none)
Every row: the plan's heat work frame (planf) is computed for the whole profile (RX_PLANF_CALC) so the cone score is against the plan."""
import sys, os, re, csv, subprocess, tempfile, shutil, hashlib
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__))
G = os.path.join(HERE, 'gains'); W = os.path.join(HERE, 'w'); os.makedirs(W, exist_ok=True)
exe = os.path.abspath(sys.argv[1]); out = sys.argv[2]; jf = sys.argv[3]; NW = int(sys.argv[4]) if len(sys.argv) > 4 else 4
OK = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX='1355', RX_MAX_H='60')
V1 = dict(RX_SEED="11", RX_START_C="18", RX_SUPPLY_AMP="0.01", RX_SUPPLY_SEED="1")
PL = {'t2': (dict(OK, RX_VARIANT='5', **V1), 't2.txt'), 'ok3L': (dict(OK, RX_VARIANT='5'), 'L.txt'), 'ok2': (dict(OK, RX_VARIANT='4'), 'L.txt'),
      'ok3p90': (dict(OK, RX_VARIANT='5', RX_PWR_X='0.9'), 'L.txt'),
      'ok3p100': (dict(OK, RX_VARIANT='5', RX_PWR_X='1.0'), 'L.txt'),
      'large': (dict(RX_PRESET='size_6h_3z', RX_MAX_H='40'), 'preset_large.txt'), 'small': (dict(RX_PRESET='size_90min_3z', RX_MAX_H='24'), 'at_small.txt'),
      'oz': (dict(OK, RX_VARIANT='5', RX_ONEZONE='1'), 'L_oz.txt')}
CONE = {'04': (19, 1.82530647, "60 90 3600 150 %.4f 0", 1052.9), '6': (29, 0.604096545, "150 %.4f 0", 1206.9), '10': (33, 0.516750028, "80 120 3600 100 %.4f 0", 1270.6)}
def nseg(cone, climb): return (3 if cone in ('04', '10') else 2) + 1 + (1 if climb else 0)
def prof_line(cone, h1, drop, rate, h2, climb, planf):
    xc, lpc, pre, pk = CONE[cone]
    pk = pk + (20 - h1) * {'04': 0.4, '6': 0.59, '10': 0.53}[cone]
    segs = [pre % (pk - 100), "60 %.4f %d" % (pk, h1 * 60), "%d %.4f %d" % (rate, pk - drop, h2 * 60)]
    if climb: segs.append("60 %.4f %d" % (pk - drop + climb, 1800))
    # the cone 04 / 10 prefix holds two segments in one string (counted by the words)
    words = " ".join(segs).split(); n = len(words) // 3
    return "RXPROF 15 cone %d xc %d lpc %.9f planf %.9f n %d | %s | glaze" % (xc, xc, lpc, planf, n, " ".join(segs))
import threading
_GL=threading.Lock()
def gfile(plant, cone, h1, drop, rate, h2, climb, exe, noct=False, tag=''):
    env, gf = PL[plant]
    rxz = [l for l in open(os.path.join(G, gf)).read().splitlines() if not l.startswith('RXPROF')]
    keep = [l for l in open(os.path.join(G, 'L.txt')).read().splitlines() if l.startswith('RXPROF') and int(l.split()[1]) != 15]
    if noct: rxz = [l.replace(' ct 1 ', ' ct 0 ') for l in rxz]
    f = os.path.join(W, 'g_%s_%s_%d_%d_%d_%d_%d%s%s.txt' % (plant, cone, h1, drop, rate, h2, climb, '_noct' if noct else '', tag))  # tag: one gains file per job, so parallel jobs of one plant never rewrite a file another is reading
    open(f, 'w', newline='\n').write('\n'.join(rxz + keep + [prof_line(cone, h1, drop, rate, h2, climb, 1.0)]) + '\n')
    e = dict(os.environ, RX_FILE=f, RX_PROF='15', RX_PLANF_CALC='1', RX_VARIANT='5')
    o = subprocess.run([exe], env=e, capture_output=True, text=True).stdout
    m = re.search(r"PLANF xc \d+ planf ([\d.]+)", o)
    if not m: raise RuntimeError('no planf ' + o[-300:])
    open(f, 'w', newline='\n').write('\n'.join(rxz + keep + [prof_line(cone, h1, drop, rate, h2, climb, float(m.group(1)))]) + '\n')
    return f
def run(line):
    p = [x.strip() for x in line.split(',', 7)]
    plant, cone, h1, drop, rate, h2 = p[0], p[1], int(p[2]), int(p[3]), int(p[4]), int(p[5])
    climb = int(p[6]) if len(p) > 6 and p[6] else 0; extra = p[7] if len(p) > 7 else ''
    with _GL: f = gfile(plant, cone, h1, drop, rate, h2, climb, exe, 'RX_NOCT=1' in extra, '_' + re.sub(r'[^\w]', '', hashlib.md5(line.encode()).hexdigest()[:10]))
    env, _ = PL[plant]
    e = dict(os.environ, RX_QUIET='1', RX_PROF='15', RX_FILE=f)
    for k in list(e):
        if k.startswith('RX_FAULT') or k in ('RX_NOCT', 'RX_SEED', 'RX_PWR_X', 'RX_TRACE', 'RX_TRACE2', 'RX_WEAK_FRAC', 'RX_WEAK_ZONE', 'RX_ONEZONE', 'RX_VARIANT', 'RX_PRESET', 'RX_START_C', 'RX_SUPPLY_AMP', 'RX_SUPPLY_SEED'): e.pop(k)
    e.update(env)
    for kv in filter(None, extra.split(';')): k, v = kv.split('=', 1); e[k] = v
    cwd = tempfile.mkdtemp(prefix='gl_')
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    if os.environ.get('GL_SAVE'): open(os.path.join(W, 'o_' + re.sub(r'[^\w.-]', '_', line) + '.txt'), 'w').write(t)
    r = dict(job=line)
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    fin, flt = (int(m.group(3)), int(m.group(4))) if m else (-1, -1); r['end_h'] = m.group(2) if m else ''
    fs = re.search(r"FINSHORT ([^\n]*)", t); tr = re.search(r"^TRIP [^\n]*?t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+ \([^)]*\)|Pico S\d+)", t, re.M)
    if re.search(r"START REFUSED", t): r['state'] = 'REFUSED'
    elif fs: r['state'] = 'FINSHORT'; r['detail'] = fs.group(1)[:90]
    elif flt == 1: r['state'] = 'FAULT'
    elif fin == 1: r['state'] = 'FINISHED'
    elif m: r['state'] = 'UNFINISHED'
    else: r['state'] = 'NORESULT'
    if tr and r['state'] == 'FAULT': r['detail'] = '%s z%s %sh' % (tr.group(4), tr.group(3), tr.group(2))
    rr = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+) (\S+) (\S+)", t, re.M)
    r['cones'] = '/'.join(rr.group(i) for i in (1, 2, 3)) if rr else ''
    wz = re.search(r"^WZR reason (\d+)", t, re.M); r['wzr'] = wz.group(1) if wz else ''
    return r
if __name__ == '__main__':
    js = [l.strip() for l in open(jf) if l.strip() and not l.startswith('#')]
    cols = ['job', 'state', 'detail', 'end_h', 'cones', 'wzr']
    done = set()
    if os.path.exists(out): done = {r['job'] for r in csv.DictReader(open(out))}
    js = [j for j in js if j not in done]
    new = not os.path.exists(out)
    with ThreadPoolExecutor(NW) as ex, open(out, 'a', newline='') as f:
        w = csv.DictWriter(f, cols, extrasaction='ignore')
        if new: w.writeheader()
        for r in ex.map(run, js): w.writerow(r); f.flush(); print(r, flush=True)
