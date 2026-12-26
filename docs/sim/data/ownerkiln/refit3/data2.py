"""Loads the 30 s binned data of the fit: t (bin centres, s), P (3, nb) delivered heater power W per bin, T (3, nb) the logged RAW thermocouple readings (NaN = none), t_stop (s, heat stop).
Either the data30.npz of prep_data.py or the committed ownerkiln2_replay.csv (columns t_s, p_*_w, tc_*, py_*, cool; -999 = no reading)."""
import numpy as np
def load(path):
    if path.endswith('.npz'):
        D = np.load(path); return D['t'], D['P'], D['T'], float(D['t_stop'])
    a = np.genfromtxt(path, delimiter=',', skip_header=1)
    T = a[:, 4:7].T.copy(); T[T < -900] = np.nan
    cool = a[:, 10] > 0.5
    return a[:, 0], a[:, 1:4].T.copy(), T, float(a[np.argmax(cool), 0]) if cool.any() else float(a[-1, 0])
