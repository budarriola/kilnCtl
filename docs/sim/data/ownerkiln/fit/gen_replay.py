"""Write ownerkiln_replay.csv: the committed replay data of the C gate (sim_ownerkiln.c).
    python gen_replay.py <data30.npz> <final_params.json> <out.csv>
Columns: bin centre t (s), heater power per zone (W, relay reconstruction x corrected CT current x 240 V, 30 s mean), the logged RAW thermocouple readings (-999 = none),
the PYTHON replay of the same input through model.py (the C plant must reproduce it within 1 C), cool-down flag (1 = after the heat stop).
Zones: bottom, mid, top."""
import json, os, sys
import numpy as np
os.environ['KILN_FIT_DATA'] = sys.argv[1]
from fit import to_plant, T_BIN, P_OBS, T_OBS, HEAT
from model import simulate
p = json.load(open(sys.argv[2]))
pl = to_plant(p['names'], p['values'], p['fixed'])
y, _ = simulate(pl, T_BIN, P_OBS)
with open(sys.argv[3], 'w', newline='\n') as f:
    f.write('t_s,p_bot_w,p_mid_w,p_top_w,tc_bot,tc_mid,tc_top,py_bot,py_mid,py_top,cool\n')
    for k in range(len(T_BIN)):
        o = [(-999.0 if not np.isfinite(T_OBS[z, k]) else T_OBS[z, k]) for z in range(3)]
        f.write('%.1f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.4f,%.4f,%.4f,%d\n' % (T_BIN[k], *P_OBS[:, k], *o, *y[:, k], 0 if HEAT[k] else 1))
print('rows', len(T_BIN))
