"""30 s binned dataset: power per zone (W, relay reconstruction x corrected-CT current x 240 V) and raw TCs. Zone order bottom, mid, top."""
import numpy as np
from load import load
RAWC = ['ch1_temp_c', 'safety_tc_c', 'ch2_temp_c']
def make(bin_s=30.0, path='readings.csv', psec='P_sec.npy', out='data30.npz'):
    d = load(path); P = np.load(psec)
    t = d['t']
    nb = int(t[-1] // bin_s)
    tb = (np.arange(nb) + 0.5) * bin_s
    Pb = np.array([[P[z, int(i * bin_s):int((i + 1) * bin_s)].mean() for i in range(nb)] for z in range(3)])
    Tb = np.full((3, nb), np.nan)
    for z, c in enumerate(RAWC):
        v = d[c]; ok = np.isfinite(v)
        idx = np.floor(t[ok] / bin_s).astype(int); s = np.bincount(idx, v[ok], minlength=nb + 1)[:nb]; n = np.bincount(idx, minlength=nb + 1)[:nb]
        Tb[z] = np.where(n > 0, s / np.maximum(n, 1), np.nan)
    # stop: first idle row after running
    st = d['state']; run = st == 'running'; i1 = len(run) - np.argmax(run[::-1]) - 1
    t_stop = t[i1 + 1]
    np.savez(out, t=tb, P=Pb, T=Tb, t_stop=t_stop, t_last=t[-1])
    print('bins', nb, 'stop', t_stop, 'last', t[-1], 'E kWh', Pb.sum(1) * bin_s / 3.6e6)
if __name__ == '__main__':
    import sys
    make(path=sys.argv[1]) if len(sys.argv) > 1 else make()
