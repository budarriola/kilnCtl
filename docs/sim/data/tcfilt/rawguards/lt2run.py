#!/usr/bin/env python3
"""LOGTUNE2 runner: fires sim_realexec (variant 4, ownerkiln2) with a gains file and returns one summary dict per run.
usage as module: run(tag, gfile, prof, bracket, extra_env) -> dict. Needs EXE (built from the okrefit tree + the KILN_TCNOISE_LEVEL port)."""
import os, re, subprocess, sys, json, itertools, hashlib
import numpy as np
from concurrent.futures import ThreadPoolExecutor
ROOT = os.environ.get('LT2_ROOT', '<scratch>')
EXE = os.environ.get('RX_EXE', ROOT + '/build/kilnctl_host_tests_sim_realexec.exe')
def prof_line(f, idx):
    for l in open(f):
        if l.startswith('RXPROF %d ' % idx): return l
def final_target(f, idx):
    l = prof_line(f, idx); body = l.split('|')[1].split(); r = [float(x) for x in body]
    return r[-2], r[-1]   # peak target, last hold s
def run(tag, gfile, prof, bracket, env=None, variation=0, witness=False, onezone=False, keep_out=False):
    tr = '%s/tr/%s.csv' % (ROOT, hashlib.md5(tag.encode()).hexdigest()[:12])
    e = dict(os.environ, KILN_OWNERKILN_BRACKET=bracket, RX_VARIANT='4', RX_MAX_H='60', RX_QUIET='1', RX_KILN_MAX='1355', RX_FILE=gfile, RX_PROF=str(prof), RX_TRACE=tr, RX_TCNTRACE=tr+'.tcn', RX_XZONE_C='150', RX_XZONE_PERIOD_S='1800')
    if witness: e['RX_WITNESS'] = '1'
    if onezone: e['RX_ONEZONE'] = '1'
    if variation == 1: e.update(RX_SEED='11', RX_START_C='18', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='1')
    if variation == 2: e.update(RX_SEED='12', RX_START_C='28', RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED='2')
    if variation >= 3: e.update(RX_SEED=str(10 + variation), RX_START_C=str(16 + (variation * 3) % 14), RX_SUPPLY_AMP='0.01', RX_SUPPLY_SEED=str(variation))
    if env: e.update({k: v for k, v in env.items() if not k.startswith('_')})
    try: o = subprocess.run([EXE], env=e, capture_output=True, text=True, timeout=1800).stdout
    except Exception as ex: return dict(tag=tag, err=str(ex))
    d = dict(tag=tag)
    m = re.search(r'ROW .*? end of run (\d+) s = ([\d.]+) h \(end of hold ([\d.]+) h\) \| finished (\d) faulted (\d)', o)
    r = re.search(r'RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.na]+) ([-+\d.na]+) ([-+\d.na]+) peakS (\d+) (\d+) (\d+) trips (\d+)', o)
    if 'START_REFUSED' in o: d['refused'] = re.search(r'START REFUSED: (.*)', o).group(1)[:160]
    if m: d.update(total_h=float(m.group(2)), hold_end_h=float(m.group(3)), finished=int(m.group(4)), faulted=int(m.group(5)))
    if r: d.update(cone=[float(r.group(i)) for i in (2, 3, 4)], peakS=[int(r.group(i)) for i in (5, 6, 7)], trips=int(r.group(8)))
    d['trip_list'] = [dict(h=float(a), zone=int(b), guard=int(c), text=t[:90]) for a, b, c, t in re.findall(r'TRIP [^\n]*? \(([\d.]+) h\) zone (\d) guard (\d+) \([^)]*\) [^:]*: ([^\[]*)', o)]
    oz = re.search(r'ONEZ_SECTIONS true face node bot/mid/top: cone_end ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS (\d+) (\d+) (\d+)', o)
    if oz: d['cone_sections']=[float(oz.group(i)) for i in (1,2,3)]; d['peak_sections']=[int(oz.group(i)) for i in (4,5,6)]
    hs = re.findall(r'HWSTAT zone (\d) ons (\d+) on_s (\d+) mean_pulse_s ([\d.]+) .*? hold_rms_S ([\d.]+) hold_max_S ([\d.]+)', o)
    if hs: d['hw'] = dict(ons=[int(x[1]) for x in hs], hold_rms=[float(x[4]) for x in hs], hold_max=[float(x[5]) for x in hs])
    g1 = re.search(r'G1PROBE [^\n]*? starts (\d+)', o); d['g1_probe_starts'] = int(g1.group(1)) if g1 else None
    g1d = re.search(r'G1DEFER used_s bot/mid/top (\d+) (\d+) (\d+)', o); d['g1_defer_used_s'] = [int(g1d.group(i)) for i in (1,2,3)] if g1d else None
    fs = re.search(r'FINSHORT ([^\n]*)', o); d['finshort'] = fs.group(1)[:120] if fs else ''
    w = re.search(r'WZR reason (\d) E ([-+\d.]+) S ([-+\d.]+) held (\d+) s', o)
    if w: d['wzr'] = dict(reason=int(w.group(1)), E=float(w.group(2)), S=float(w.group(3)), held_s=int(w.group(4)))
    dg = re.search(r'DIAG max lag behind target bot/mid/top (\d+) (\d+) (\d+) C; seconds lag>46C ([\d.]+) ([\d.]+) ([\d.]+); ramp lock ([\d.]+) h; stretch ([\d.]+) h; arrival wait (\d+) s', o)
    if dg: d['diag'] = dict(maxlag=[int(dg.group(i)) for i in (1, 2, 3)], lag46_s=[float(dg.group(i)) for i in (4, 5, 6)], lock_h=float(dg.group(7)), stretch_h=float(dg.group(8)), arrival_wait_s=int(dg.group(9)))
    tt = tr + '.tcn'
    if os.path.exists(tt):
        try:
            b = np.genfromtxt(tt, delimiter=',', names=True)
            nzz = 1 if onezone else 3
            zc = (env or {}).get('_zone', 2 if not onezone else 0)
            dwm = (b['dwell'] > 0) & (b['sp'] > 300) & (b['state'] == 1)
            hrs = b['t'][-1] / 3600.0
            d['edges_per_h'] = [float(b['edges%d' % z][-1] / hrs) for z in range(nzz)]
            d['zone_noise'] = zc
            w = b['w%d' % zc] / 60.0; pdz = b['pd%d' % zc]
            if dwm.sum() > 20:
                d['hold_duty_sd'] = float(np.std(pdz[dwm])); d['hold_win_sd'] = float(np.std(w[dwm])); d['hold_duty_mean'] = float(np.mean(w[dwm]))
            act = (b['sp'] > 300) & (b['state'] == 1)
            d['all_win_sd'] = float(np.std(w[act])) if act.sum() > 20 else None
            d['all_pd_sd'] = float(np.std(pdz[act])) if act.sum() > 20 else None
            # step-to-step switching of the PID duty: mean abs change per 10 s row in the dwell rows
            if dwm.sum() > 20: d['hold_pd_absdiff'] = float(np.mean(np.abs(np.diff(pdz[dwm]))))
        except Exception as ex: d['tcn_err'] = str(ex)
        os.remove(tt)
    if os.path.exists(tr):
        try:
            a = np.genfromtxt(tr, delimiter=',', names=True)
            t, sp, seg, dw = a['t'], a['sp'], a['seg'], a['dwell']
            S = np.vstack([a['s0'], a['s1'], a['s2']]); M = np.vstack([a['m0'], a['m1'], a['m2']])
            nz = 1 if onezone else 3
            d['peak_true_any'] = float(S[:nz].max()); d['peak_read_any'] = float(M[:nz].max())
            climb = (dw == 0) & (S[:nz].mean(0) > 300) & (sp > S[:nz].mean(0) - 60)
            sprd = S[:nz].max(0) - S[:nz].min(0)
            if nz > 1: d['read_spread_max'] = float((M[:nz].max(0) - M[:nz].min(0)).max())
            if nz > 1 and climb.any():
                hot = climb & (S.mean(0) > 800)
                d['spread_climb'] = dict(mean=float(sprd[climb].mean()), max=float(sprd[climb].max()), max_above800=float(sprd[hot].max()) if hot.any() else None)
            lastseg = seg.max(); tgt = sp.max()
            dwm = dw > 0
            end = dwm & (seg == lastseg)
            if end.any(): d['over_end'] = [float((M[z][end] - sp[end]).max()) for z in range(nz)]
            oth = dwm & (seg != lastseg)
            if oth.any(): d['over_hold'] = [float((M[z][oth] - sp[oth]).max()) for z in range(nz)]
            d['target_max'] = float(tgt)
            # time (h) the hottest reading passes 1000, 1100
            for lim in (1000, 1100, 1150):
                ix = np.where(M[:nz].mean(0) >= lim)[0]
                d['t_%d_h' % lim] = float(t[ix[0]] / 3600) if len(ix) else None
            # climb rate at full duty near 1000, 1100: mean duty > .95
            d_all = np.vstack([a['d0'], a['d1'], a['d2']])[:nz].mean(0)
            d_all_z = np.vstack([a['d0'], a['d1'], a['d2']])[:nz]
            # guard 3 margin: longest stretch each zone's commanded duty was exactly 0 (10 s rows) and the reading rise over it
            g3 = []
            for z in range(nz):
                off = (d_all_z[z] <= 0.0) & (t > 300)
                best = (0, 0.0, 0.0); i = 0; n = len(off)
                while i < n:
                    if off[i]:
                        j = i
                        while j + 1 < n and off[j + 1]: j += 1
                        dur = float(t[j] - t[i] + 10)
                        if dur >= 600:
                            rise = float(M[z][i:j + 1].max() - M[z][i]); rate = rise / dur * 60.0
                            if dur > best[0]: best = (dur, rise, rate)
                        i = j + 1
                    else: i += 1
                g3.append(best)
            d['g3_off_longest_s_rise_rate'] = [[round(x, 2) for x in b] for b in g3]
            for lim in (1000, 1050, 1100, 1150):
                w_ = (np.abs(M[:nz].mean(0) - lim) < 30)
                if w_.sum() > 6:
                    tt, yy = t[w_], M[:nz].mean(0)[w_]
                    d['rate_%d_cpm' % lim] = float(np.polyfit(tt, yy, 1)[0] * 60); d['duty_%d' % lim] = float(d_all[w_].mean())
        except Exception as ex: d['trace_err'] = str(ex)
        os.remove(tr)
    if keep_out: d['out'] = o
    return d
def pool(jobs, workers=14):
    with ThreadPoolExecutor(workers) as p: return list(p.map(lambda j: run(**j), jobs))
