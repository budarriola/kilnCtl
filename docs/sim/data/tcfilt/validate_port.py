"""TCFILT: check the replay (ZOH to 1 Hz + python port of tc_lag_comp) against the log's own corr0 (tc_lag_corr_c of the top zone, MEASURED)."""
import csv, sys, statistics as st, datetime
sys.path.insert(0, '.')
from replay_filters import series, R, hh
from lagcomp import Lag
a, b = '12-26 08:00', '12-26 09:30'
idx = [i for i, r in enumerate(R) if a <= hh(r['t']) < b]
t0 = float(R[idx[0]]['t'])
x = series(a, b); L = Lag(60.0); corr = []
for v in x: L.step(v); corr.append(L.corr)
lg = [float(R[i]['corr0']) for i in idx]; ts = [float(R[i]['t']) - t0 for i in idx]
rep = [corr[min(len(corr) - 1, int(t))] for t in ts]
print('log corr0: mean %.2f sd %.2f min %.1f max %.1f' % (st.mean(lg), st.pstdev(lg), min(lg), max(lg)))
print('replay   : mean %.2f sd %.2f min %.1f max %.1f' % (st.mean(rep), st.pstdev(rep), min(rep), max(rep)))
print('corr(log, replay) %.2f' % (st.correlation(lg, rep)))
