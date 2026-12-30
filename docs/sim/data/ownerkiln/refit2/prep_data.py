"""From a run folder (readings.csv, snapshot_start.json of kiln_run_logger) to data30.npz: relay reconstruction x measured zone current x 240 V (first generation's power.py, relay.py, data30.py).
    python prep_data.py <run folder> <work dir>      (PYTHONPATH = ../fit)"""
import os, shutil, sys
import numpy as np
import power, data30
from load import load
run, work = sys.argv[1], sys.argv[2]
os.makedirs(work, exist_ok=True)
csv = os.path.join(work, 'readings.csv'); shutil.copyfile(os.path.join(run, 'readings.csv'), csv)  # the logger may still be appending
d = load(csv)
o, st = power.build(d, ct_masks=power.ct_masks_from_snapshot(os.path.join(run, 'snapshot_start.json')))
for s in st: print('zone %d relay match (rule) %.3f / (corrected) %.3f, I(T) = %.4f %+.6f*T, hot median %.2f A' % (s[0], s[2], s[1], s[3][0], s[3][1], s[4]))
np.save(os.path.join(work, 'P_sec.npy'), o['P_sec'])
data30.make(path=csv, psec=os.path.join(work, 'P_sec.npy'), out=os.path.join(work, 'data30.npz'))
