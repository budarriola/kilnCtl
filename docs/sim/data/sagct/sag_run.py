"""sag_run.py <rows.txt> <out.csv> [workers]: SAGCT gate runner (host simulation; uses ../hold60/rev_run.py). SG_ENV = space separated ENV=V added to every row (the sensor model: RX_CT_NOISE_A=0.15 ...), HV_EXE = base or new sim_realexec build.
HV_EXE = sim_realexec build (base or new), HV_WORK = scratch, HD_BASEE = json cache of the undisturbed end per (plant,cone,hold) (made with the base build).
A row: `tag plant cone hold when pw mins [ENV=V ...]`; when = none | last100 | arrive | mid (the sag starts 6000 s / 300 s before the arrival A = E - hold*60, or at A + hold*30 s); pw 0 runs as 0.01; when = A+300: 300 s after the arrival; RX_FAULT_T=dip+100: the fault 100 s after the sag starts (pw 1 = no sag, the same fault second). Output = rev_run columns plus the sag start, the end of the sag and the trip second relative to the return of the power."""
import sys, os, csv, json, threading
sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'hold60'))
SGE = os.environ.get('SG_ENV', '').split()
import rev_run as R
from concurrent.futures import ThreadPoolExecutor
R.PL['lg_2z'] = (dict(RX_PRESET='size_6h_2z', RX_NZ='2', RX_MAX_H='40'), 'preset_large.txt', 0)  # SAGCT: two-zone plants (the presets of sim_kiln_presets.c)
R.PL['sm_2z'] = (dict(RX_PRESET='size_45min_2z', RX_NZ='2', RX_MAX_H='24'), 'preset_small.txt', 0)
bf = os.environ.get('HD_BASEE', os.path.join(os.environ['HV_WORK'], 'basee.json')); lock = threading.Lock()
cache = json.load(open(bf)) if os.path.exists(bf) else {}
def baseE(pl, c, h):
    k = '%s|%s|%d' % (pl, c, h)
    with lock:
        if k in cache: return cache[k]
    r = R.run(('base', pl, c, h, 'std', 0, list(SGE))); E = float(r['end_h']) * 3600
    with lock: cache[k] = E; json.dump(cache, open(bf, 'w'))
    return E
def job(l):
    tag, pl, c, h, w, pw, mins = l[:7]; extra = l[7:] + SGE; h = int(h); env = list(extra); t0 = 0; E = 0
    if w != 'none':
        E = baseE(pl, c, h); A = E - h * 60; pw = float(pw); mins = float(mins)
        t0 = {'last100': A - 6000, 'arrive': A - 300, 'mid': A + h * 30}[w] if w in ('last100', 'arrive', 'mid') else A + float(w[1:]) if w[0] == 'A' else float(w)
        env = ['RX_FAULT_T=%d' % (t0 + float(e[14:].replace('+-', '-'))) if e.startswith('RX_FAULT_T=dip+') else e for e in env]
        env += ['RX_PWRDROP_AT_S=%d' % t0, 'RX_PWRDROP_X=%g' % max(pw, 0.01), 'RX_PWRDROP_LEN_S=%d' % int(mins * 60)]
    r = R.run((tag, pl, c, h, 'std', 0, env)); back = t0 + float(mins) * 60 if w != 'none' else 0
    tm = r['trip'].split('@')[-1] if r['trip'] else ''
    r.update(when=w, pw=pw, mins=mins, dip0=int(t0), back=int(back), rel=(int(tm) - int(back)) if tm and w != 'none' else '', baseE=int(E)); return r
if __name__ == '__main__':
    rows = [l.split('#')[0].split() for l in open(sys.argv[1])]; rows = [l for l in rows if l]; W = int(sys.argv[3]) if len(sys.argv) > 3 else 2
    cols = R.COLS + ['when', 'pw', 'mins', 'dip0', 'back', 'rel', 'baseE']; out = sys.argv[2]
    done = {r['tag'] for r in csv.DictReader(open(out))} if os.path.exists(out) else set()  # resumable: rows already in the output are skipped
    rows = [l for l in rows if l[0] not in done]
    for k in sorted({(l[1], l[2], int(l[3])) for l in rows}): R.peak(k[1], k[2], 'std')  # serial: the peak solve shares one scratch file
    with ThreadPoolExecutor(W) as ex: list(ex.map(lambda k: baseE(*k), sorted({(l[1], l[2], int(l[3])) for l in rows if l[4] != 'none'})))  # once per key before the rows: two rows of one key would share the base run's files
    new = not os.path.exists(out)
    with open(out, 'a', newline='') as fo:
        wr = csv.DictWriter(fo, cols, extrasaction='ignore')
        if new: wr.writeheader()
        with ThreadPoolExecutor(W) as ex:
            for r in ex.map(job, rows): wr.writerow(r); fo.flush()
    print('DONE', len(rows))
