import csv, json, datetime as dt, numpy as np
import os
D=os.environ.get("KILN_RUN_DIR","logs/kiln_runs/autotune_2026-12-25/").rstrip("/")+"/"   # read only; set KILN_RUN_DIR to the main tree copy of the run
def f(x):
    try: return float(x)
    except: return np.nan
def load():
    R=[]
    for r in csv.DictReader(open(D+"readings.csv")):
        t=dt.datetime.strptime(r['time_iso'],"%Y-%m-%dT%H:%M:%SZ")
        R.append(dict(t=t,ph=r['at_phase'],T=[f(r['z%d_temp_c'%z]) for z in range(3)],U=[f(r['z%d_duty'%z]) for z in range(3)],
          ON=[f(r['z%d_relay_on'%z]=='True') for z in range(3)] , sp=f(r['z0_setpoint_c']),
          raw=[f(r['ch2_temp_c']),f(r['safety_tc_c']),f(r['ch1_temp_c'])], amps=[f(r['z%d_zone_amps'%z]) for z in range(3)]))
    return R
def azdwell():
    out=[]
    for l in open(D+"poll.jsonl"):
        d=json.loads(l); a=d.get('autotune') or {}
        out.append((d['t'],a.get('az_dwell_s'),a.get('az_phase_name')))
    return out
