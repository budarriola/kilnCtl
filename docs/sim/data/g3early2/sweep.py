import sys, os, re, itertools, subprocess, csv
from concurrent.futures import ThreadPoolExecutor
exe, G, out = sys.argv[1:4]; mode = sys.argv[4] if len(sys.argv) > 4 else 'A'
OWN = dict(KILN_OWNERKILN_BRACKET='nom', RX_KILN_MAX=1355)
PL = {'ok3_3z': dict(OWN, RX_VARIANT=5), 'own2_3z': dict(OWN, RX_VARIANT=4), 'ok_3z': dict(OWN, RX_VARIANT=3),
      'ok3_1z': dict(OWN, RX_VARIANT=5, RX_ONEZONE=1), 'own2_1z': dict(OWN, RX_VARIANT=4, RX_ONEZONE=1),
      'large_1z': dict(RX_PRESET='size_6h_3z', RX_ONEZONE=1), 'large_3z': dict(RX_PRESET='size_6h_3z')}
GAINS = {'ok3_3z': ['L','Ln','B'], 'own2_3z': ['L','Ln','B'], 'ok_3z': ['L','Ln','B'], 'large_3z': ['preset_large'],
         'ok3_1z': ['L_oz','B_oz'], 'own2_1z': ['L_oz','B_oz'], 'large_1z': ['preset_large']}
PROFS = [100,110,120,200,201,202,203,204,205]
jobs = []
if mode == 'A':
    for pl in PL:
        for g in GAINS[pl]:
            for p in PROFS:
                for pw in (0.85, 1.0):
                    for st in (20, 100):
                        jobs.append(dict(pl=pl,g=g,prof=p,pw=pw,st=st,noise=0,lag=0,seed=5))
elif mode == 'B':
    for pl in PL:
        for g in GAINS[pl]:
            for p in PROFS:
                for pw in (0.8,0.9,1.0):
                    for st in (20,60,100):
                        for noise in (0,2):
                            for lag in (0,60):
                                if (noise,lag)==(0,0) and pw in(1.0,) and st in(20,100): pass
                                jobs.append(dict(pl=pl,g=g,prof=p,pw=pw,st=st,noise=noise,lag=lag,seed=5))
def run(j, extra=None, nct=True, maxh=2):
    e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, j['g'] + '.txt'), RX_PROF=str(j['prof']), RX_PWR_X=str(j['pw']), RX_SEED=str(j['seed']), RX_MAX_H=str(maxh))
    if nct: e['RX_NOCT'] = '1'
    e['RX_START_C'] = str(j['st'])
    if j['noise']: e['RX_NOISE_C'] = str(j['noise'])
    if j['lag']: e['RX_TCLAG_S'] = str(j['lag'])
    e.update({k: str(v) for k, v in PL[j['pl']].items()})
    if extra: e.update(extra)
    t = subprocess.run([exe], env=e, capture_output=True, text=True, errors='replace', timeout=600).stdout
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)", t, re.M)
    m = re.search(r"^ROW .*? finished (\d) faulted (\d)", t, re.M)
    r = dict(j); r['fault'] = 'REFUSED' if 'START REFUSED' in t else (f"{tr.group(4)}@{tr.group(1)}z{tr.group(3)}" if tr else ('RUN' if m else 'ERR'))
    return r
if __name__ == '__main__':
    with ThreadPoolExecutor(4) as ex: rs = list(ex.map(run, jobs))
    with open(out, 'w', newline='') as f:
        w = csv.DictWriter(f, fieldnames=list(rs[0])); w.writeheader(); w.writerows(rs)
    from collections import Counter
    print(Counter(r['fault'].split('@')[0] for r in rs))
