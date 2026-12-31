"""rev_run.py <rows.txt> <out.csv> [workers]: runner of the HOLD60-COLD review (host simulation). HV_EXE = a sim_realexec build that reads HR_MODE
(0 the old credit rule, 1 no credit on the peak hold, 2 no credit in a firing) and prints HREND at every dwell end (a temporary local edit, not committed); HV_WORK = scratch folder. A row: tag plant cone hold form modes [ENV=V ...]; form: std | pre:<C below peak or =T>:<min> | post:<T>:<min> ; '+' joins two."""
import sys, os, re, csv, subprocess, tempfile, shutil, time
from concurrent.futures import ThreadPoolExecutor, as_completed
S = os.environ.get('HV_WORK', tempfile.gettempdir()).replace('\\', '/'); exe = os.environ['HV_EXE']
D = os.path.dirname(os.path.dirname(os.path.abspath(__file__))).replace('\\', '/') + '/'; G = D + 'onezover/g/'
src = open(D + 'hold60/hr_run.py').read()
ns = {'__file__': D + 'hold60/hr_run.py'}
a = src.index("OK = dict("); b = src.index("PLANF = {}")
exec(src[a:b], ns); PL = ns['PL']; PIDX = ns['PIDX']
W = S + '/gw'; os.makedirs(W, exist_ok=True)
HEAD = {'04': 'cone 19 xc 19 lpc 1.82530647', '6': 'cone 29 xc 29 lpc 0.604096545', '10': 'cone 33 xc 33 lpc 0.516750028'}
START = {'04': [(60, 90, 3600), (150, None, 0)], '6': [(150, None, 0)], '10': [(80, 120, 3600), (100, None, 0)]}
def segs(cone, hold, form, pk):
    s = [[r, pk - 100 if t is None else t, h] for r, t, h in START[cone]]
    post = []
    for f in form.split('+'):
        k = f.split(':')
        if k[0] == 'pre':
            T = float(k[1][1:]) if k[1][0] == '=' else pk - float(k[1]); m = int(float(k[2]) * 60)
            i = next((i for i, q in enumerate(s) if q[1] >= T - 1e-6), None)
            if i is None: s.append([60, T, m])
            elif abs(s[i][1] - T) < 1e-6: s[i][2] = m
            else: s.insert(i, [s[i][0], T, m])
        elif k[0] == 'post': post.append([float(k[3]) if len(k) > 3 else 150, float(k[1]), int(float(k[2]) * 60)])
    return s + [[60, pk, hold * 60]] + post, len(s)
def line(cone, sg, planf):
    return 'RXPROF %d %s planf %.9f n %d | %s | x' % (PIDX[cone], HEAD[cone], planf, len(sg), ' '.join('%g %.4f %d' % tuple(q) for q in sg))
def pf(cone, sg, f):
    base = [l for l in open(G + 'L.txt').read().splitlines() if not l.startswith('RXPROF')]
    open(f, 'w', newline='\n').write('\n'.join(base + [line(cone, sg, 1.0)]) + '\n')
    o = subprocess.run([exe], env=dict(os.environ, RX_FILE=f, RX_PROF=str(PIDX[cone]), RX_PLANF_CALC='1', RX_VARIANT='5'), capture_output=True, text=True).stdout
    return float(re.search(r'PLANF xc \d+ planf ([\d.]+)', o).group(1))
PK = {}
def peak(cone, hold, form):
    heat = '+'.join(f for f in form.split('+') if not f.startswith('post')) or 'std'
    k = (cone, hold, heat)
    if k not in PK:
        lo, hi = {'04': (950, 1080), '6': (1080, 1235), '10': (1150, 1300)}[cone]
        for _ in range(13):
            m = (lo + hi) / 2
            if pf(cone, segs(cone, hold, heat, m)[0], W + '/pk.txt') < 1: lo = m
            else: hi = m
        PK[k] = round((lo + hi) / 2, 2)
    return PK[k]
def run(j):
    tag, pl, cone, hold, form, mode, env = j
    if form.startswith('raw:'):  # raw:rate,T,min;rate,T,min
        sg = [[float(x) for x in q.split(',')] for q in form[4:].split(';')]; sg = [[r, t, int(m * 60)] for r, t, m in sg]; ip = max(range(len(sg)), key=lambda i: sg[i][1]); pk = sg[ip][1]
    else:
        pk = peak(cone, hold, form); sg, ip = segs(cone, hold, form, pk)
    f = W + '/%s_%d.txt' % (re.sub(r'\W', '_', tag + form + pl + cone + str(hold)), mode)
    g0 = [l for l in open(G + PL[pl][1]).read().splitlines() if not (l.startswith('RXPROF') and int(l.split()[1]) in (14, 15, 16))]
    open(f, 'w', newline='\n').write('\n'.join(g0 + [line(cone, sg, 1.0)]) + '\n')
    e = {k: v for k, v in os.environ.items() if not k.startswith('RX_')}
    e.update(PL[pl][0]); e.update(RX_QUIET='1', RX_PROF=str(PIDX[cone]), RX_FILE=f, HR_MODE=str(mode))
    for kv in env: k, v = kv.split('=', 1); e[k] = v
    cwd = tempfile.mkdtemp(prefix='hv_', dir=W); t0 = time.time()
    try: t = subprocess.run([exe], env=e, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=5400).stdout
    except Exception as ex: t = 'ERR %s' % ex
    finally: shutil.rmtree(cwd, ignore_errors=True)
    if os.environ.get('HV_KEEP'): open(f[:-4] + '.out', 'w').write(t)
    r = dict(tag=tag, plant=pl, cone=cone, hold=hold, form=form, mode=mode, env=' '.join(env), pk=pk, wall='%.0f' % (time.time() - t0))
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_h'], r['fin'], r['flt'] = (m.group(2), m.group(3), m.group(4)) if m else (t[:60].replace('\n', ' '), -1, -1)
    if 'START REFUSED' in t: r['fin'] = 'REFUSED'
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M); r['trip'] = '%s@%s' % (tr.group(4), tr.group(1)) if tr else ''
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS (\S+)", t, re.M); r['cone_true'] = '/'.join(m.groups()[:3]) if m else ''; r['peakS'] = m.group(4) if m else ''
    r['holds'] = ' '.join('%d@%s:%s/%s(w%s,wd%s%s%s)' % (int(x[0]), x[1], x[3], x[2], x[4], x[6], ',hh' if x[7] == '0' else '', ',R' + x[10] if x[10] != '0' else '') for x in re.findall(r"^HREND seg (\d+) tgt (\S+) nominal (\d+) elapsed (\d+) wall (\d+) spend (\d+) would (\d+) timed (\d) hhmed (\d) hhwall (\d+) rel (\d+)", t, re.M))
    r['flip'] = ' | '.join(re.findall(r"^HRFLIP (.*)$", t, re.M)[:4]); r['nflip'] = len(re.findall(r"^HRFLIP", t, re.M))
    m = re.search(r"^HHEND hold_heat_end_s (\d+) finish_short_run (\d) shortfall_c ([\d.]+)", t, re.M); r['fshort'] = m.group(2) if m else ''
    m = re.search(r"arrival wait (\d+) s; weak-zone release mask (\d+)", t); r['wz'] = m.group(2) if m else ''
    return r
COLS = ['tag', 'plant', 'cone', 'hold', 'form', 'mode', 'env', 'pk', 'cone_true', 'peakS', 'end_h', 'fin', 'flt', 'trip', 'fshort', 'wz', 'holds', 'nflip', 'flip', 'wall']
if __name__ == '__main__':
    out = sys.argv[2]; js = []
    for l in open(sys.argv[1]):
        l = l.split('#')[0].split()
        if not l: continue
        for m in l[5].split(','): js.append((l[0], l[1], l[2], int(l[3]), l[4], int(m), l[6:]))
    done = set()
    if os.path.exists(out): done = {(r['tag'], r['plant'], r['cone'], r['hold'], r['form'], r['mode'], r['env']) for r in csv.DictReader(open(out))}
    js = [j for j in js if (j[0], j[1], j[2], str(j[3]), j[4], str(j[5]), ' '.join(j[6])) not in done]
    for j in js:
        if not j[4].startswith('raw:'): peak(j[2], j[3], j[4])
    print('rows', len(js), PK, flush=True); new = not os.path.exists(out)
    with ThreadPoolExecutor(int(sys.argv[3]) if len(sys.argv) > 3 else 4) as ex, open(out, 'a', newline='') as fo:
        w = csv.DictWriter(fo, COLS, extrasaction='ignore')
        if new: w.writeheader()
        for fu in as_completed([ex.submit(run, j) for j in js]):
            r = fu.result(); w.writerow(r); fo.flush()
            print(r['tag'], r['plant'], 'c' + r['cone'], r['hold'], r['form'], 'M%d' % r['mode'], r['env'], '|', r['cone_true'], 'pk', r['peakS'], r['end_h'] + 'h', 'fin', r['fin'], r['trip'], 'fs', r['fshort'], 'wz', r['wz'], '|', r['holds'], '| flips', r['nflip'], r['flip'][:120], '|', r['wall'] + 's', flush=True)
    print('DONE')
