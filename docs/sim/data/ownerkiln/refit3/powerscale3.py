"""Free power scale per zone (ps0..2, 1.000 = logged zone current x 240 V) with every other value of final_params3.json fixed; fit on all bins. Reports the effective power at 20 C and the scale needed.
    python powerscale3.py <data30.npz>   (KILN_FIT_DATA, FITALL=1 are set here)"""
import json, os, sys
os.environ['KILN_FIT_DATA'] = sys.argv[1]; os.environ['FITALL'] = '1'; os.environ['DUTYREP'] = '0'
import numpy as np
import fit3
J = json.load(open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'final_params3.json')))
pins = dict(zip(J['names'], J['values'])); pins.update(J['pins']); fit3.W_DUTY = 0.0
from multiprocessing import Pool
if __name__ == '__main__':
    with Pool(3) as pool:
        v, rms = fit3.lm(['ps0', 'ps1', 'ps2'], [1.0, 1.0, 1.0], extra=pins, iters=15, pool=pool, verbose=False)
    r0 = np.sqrt((fit3.residuals((['ps0'], [1.0], pins)) ** 2).mean())
    print('scales', np.round(v, 4), 'rms %.3f (1.000: %.3f)' % (rms, r0))
    i0 = np.array([14.884, 14.634, 13.546])
    print('effective power at 20 C, W:', np.round(i0 * 240 * np.array(v)), ' logged current x 240 V:', np.round(i0 * 240), ' nominal 3600 W per zone')
