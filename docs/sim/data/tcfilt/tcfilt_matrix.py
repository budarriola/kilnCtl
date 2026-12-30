#!/usr/bin/env python3
"""TCFILT part A closed loop (SIMULATED). usage: tcfilt_matrix.py <exe dir> <out dir> [--plants 1z,3z] [--seeds 77,5,9,13,21] [--jobs 4]
One config = plant x disturbance x filter x seed: autotune at the cone 6 level (tube study, REAL guard mode) -> its gains -> three firings through the real executor: cone 04 (RXPROF 14), cone 6 (15), cone 10 (16), h10 profiles.
The filter is KILN_TCFILT (sim_plant reading, before the sheath-lag correction; the autotune and the executor and all guards see it), the hold-lead scaling is KILN_TCHOLD. Disturbance: KILN_TCNOISE_LEVEL (two-level raw offset).
Results: one JSON line per config in <out>/results.jsonl."""
import os, re, sys, json, subprocess, argparse, itertools, tempfile
from concurrent.futures import ThreadPoolExecutor
HERE = os.path.dirname(os.path.abspath(__file__)); OK = os.path.join(HERE, '..', 'ownerkiln'); sys.path.insert(0, OK)
import ownerkiln_rows as ok
G3 = ok.G3
a = argparse.ArgumentParser(); a.add_argument('exe'); a.add_argument('out'); a.add_argument('--plants', default='1z,3z'); a.add_argument('--seeds', default='77,5,9,13,21'); a.add_argument('--jobs', type=int, default=4)
a.add_argument('--noises', default='none,decay,c8,c15'); a.add_argument('--filters', default='none,lp:10,lp:20,lp:30,ma:60,lp:20+h,lp:30+h,none+h'); a.add_argument('--bracket', default='nom')
A = a.parse_args(); os.makedirs(A.out, exist_ok=True)
TUBE = os.path.join(A.exe, 'kilnctl_host_tests_sim_tube_study.exe'); RX = os.path.join(A.exe, 'kilnctl_host_tests_sim_realexec.exe')
PROF = {'cone04': 14, 'cone6': 15, 'cone10': 16}
NOISE = {'none': None, 'decay': (8, 1.5, 7200), 'c8': (8, 8, 1), 'c15': (15, 15, 1)}  # H0, H1, decay_s ; raw offset while the zone's own relay is closed
def cfg_env(plant, noise, filt, seed):
    e = {'KILN_OWNERKILN_BRACKET': A.bracket}
    nz = {'1z': 0, '3z': 1}[plant]  # the zone that cycles: the one-zone plant's only zone, the middle zone of three (the top is saturated at cone 6 in the sim)
    if NOISE[noise]: h0, h1, d = NOISE[noise]; e['KILN_TCNOISE_LEVEL'] = '%d,%g,%g,%g,940,%d' % (nz, h0, h1, d, seed)
    spec, _, h = filt.partition('+')
    if spec != 'none': e['KILN_TCFILT'] = spec
    if h: e['KILN_TCHOLD'] = '0.25,0.5'
    return e
def sh(exe, env, timeout=3600):
    e = dict(os.environ); e.update(env)
    return subprocess.run([exe], capture_output=True, text=True, env=e, timeout=timeout).stdout
def one(job):
    plant, noise, filt, seed = job; env = cfg_env(plant, noise, filt, seed)
    r = dict(plant=plant, noise=noise, filt=filt, seed=seed)
    base = {'KILN_TUBE_PART': 'ownerreal', 'KILN_OWNERREAL_VARIANTS': '3', 'KILN_TUBE_REAL_STOP': '1', 'KILN_TUBE_TTEST': ok.T_TEST_CONE6, 'KILN_G1AT_ATONLY': '1', 'KILN_TUBE_KILNMAX': ok.KILN_MAX, 'KILN_TUBE_CT': '1', 'KILN_ATHIGH_RELIEF': '1'}
    rxb = {'RX_VARIANT': '3', 'RX_MAX_H': '48', 'RX_QUIET': '1', 'RX_KILN_MAX': ok.KILN_MAX}
    if plant == '1z': one_ = {'KILN_ONEZONE': '1', 'KILN_OWNERKILN_ONEZ_TC': 'top'}; base.update(one_); rxb.update(one_); rxb['RX_ONEZONE'] = '1'
    o = sh(TUBE, dict(env, **base))
    m = re.search(r'autotune: state (\d+) .*?ended at (\d+) s .*?T_test (\d+) C, dwell (\d+) s, peak (\d+) C, reason "([^"]*)"', o)
    r['at_row'] = ok.autotune_row(o, onez=(plant == '1z'))
    if m: r['at_end_h'] = round(int(m.group(2)) / 3600, 2); r['at_dwell_s'] = int(m.group(4)); r['at_peak'] = int(m.group(5)); r['at_reason'] = m.group(6)
    r['at_trips'] = (re.search(r'guard trips during the autotune \(count mode; ESP\+Pico\): (\d+)', o) or [0, '?'])[1]
    zl = re.findall(r'^RXZ (\d) kp (\S+) ki (\S+) .*? k (\S+) tau (\S+) dead (\S+) ', o, re.M)
    r['gains'] = [dict(zone=int(z), kp=float(kp), ti=(float(kp) / float(ki) if float(ki) > 0 else None), K=float(k), tau=float(t), dead=float(d)) for z, kp, ki, k, t, d in zl]
    r['storable'] = (re.search(r'storable: ([a-z ]+)', r['at_row']) or [0, '?'])[1].strip()
    plant_l = re.search(r'^RXPLANT .*$', o, re.M)
    if plant_l and zl:
        for cone, idx in PROF.items():
            pl = [l for l in open(G3).read().splitlines() if l.startswith('RXPROF %d ' % idx)][0]
            fd, fn = tempfile.mkstemp(suffix='.txt', dir=A.out); os.close(fd)
            open(fn, 'w').write(plant_l.group(0) + '\n' + '\n'.join(re.findall(r'^RXZ .*$', o, re.M)) + '\n' + pl + '\n')
            tr = fn + '.trace.csv'
            ox = sh(RX, dict(env, **rxb, RX_FILE=fn, RX_PROF=str(idx), RX_TCNTRACE=tr))
            res = re.search(r'^RESULT .*cone_bot_mid_top ([+-][\d.]+) ([+-][\d.]+) ([+-][\d.]+) peakS (\S+) (\S+) (\S+) trips (\d+)', ox, re.M)
            row = re.search(r'^ROW .*end of run ([\d.]+) s = ([\d.]+) h .*finished (\d) faulted (\d)', ox, re.M)
            hw = re.findall(r'^HWSTAT zone (\d) ons (\d+) on_s (\d+) .*? run_s (\d+) .*?hold_rms_S ([\d.]+) hold_max_S ([\d.]+)', ox, re.M)
            sec = re.search(r'ONEZ_SECTIONS true face node bot/mid/top: cone_end ([+-][\d.]+) ([+-][\d.]+) ([+-][\d.]+)', ox)
            tripl = re.findall(r'^TRIP .*$', ox, re.M)
            d = {}
            if res: d['cone'] = [float(res.group(i)) for i in (1, 2, 3)]; d['peakS'] = [res.group(i) for i in (4, 5, 6)]; d['ntrips'] = int(res.group(7))
            if row: d['hours'] = float(row.group(2)); d['finished'] = row.group(3) == '1'; d['faulted'] = row.group(4) == '1'
            if sec: d['sec_cone_end'] = [float(x) for x in sec.groups()]
            d['hw'] = {z: dict(edges_per_h=round(2 * int(ons) / (int(run) / 3600), 1), hold_rms=float(hr), hold_max=float(hm)) for z, ons, on_s, run, hr, hm in hw if int(run) > 0}
            d['trips'] = [t[:160] for t in tripl[:3]]
            # PID duty swing in the final hold (dwell rows of the trace): sd and p2p of the disturbed zone's PID duty
            try:
                import csv, statistics as st
                T = list(csv.DictReader(open(tr)))
                z = 'pd0' if plant == '1z' else 'pd1'
                dw = [float(t[z]) for t in T if t['dwell'] == '1']
                if len(dw) > 10: d['duty_sd'] = round(st.pstdev(dw), 4); d['duty_p2p'] = round(max(dw) - min(dw), 3)
            except Exception as ex: d['trace_err'] = str(ex)
            for f in (fn, tr):
                try: os.remove(f)
                except OSError: pass
            r[cone] = d
    return r
jobs = []
for plant in A.plants.split(','):
    for noise in A.noises.split(','):
        for filt in A.filters.split(','):
            for seed in ([0] if noise == 'none' else [int(s) for s in A.seeds.split(',')]): jobs.append((plant, noise, filt, seed))
print(len(jobs), 'configs', flush=True)
with ThreadPoolExecutor(A.jobs) as ex, open(os.path.join(A.out, 'results.jsonl'), 'a') as f:
    for r in ex.map(one, jobs): f.write(json.dumps(r) + '\n'); f.flush()
