import numpy as np
import csv,datetime as dt
L="<main tree>/logs/kiln_runs/autotune_2026-12-25/readings.csv"
def f(x):
    try:return float(x)
    except:return None
def load():
    R=[]
    for r in csv.DictReader(open(L)):
        t=dt.datetime.strptime(r['time_iso'],"%Y-%m-%dT%H:%M:%SZ")
        R.append(dict(t=t,at=r['at_phase'],sub=r['at_sub_phase'],st=r['at_state'],
          T=[f(r['z0_temp_c']),f(r['z1_temp_c']),f(r['z2_temp_c'])],
          D=[f(r['z0_duty']),f(r['z1_duty']),f(r['z2_duty'])],
          sp=f(r['z0_setpoint_c']),raw=[f(r['ch2_temp_c']),f(r['safety_tc_c']),f(r['ch1_temp_c'])],
          enc=f(r['enclosure_c']),ct=[f(r['ct1_amps']),f(r['ct0_amps']),f(r['ct2_amps'])]))
    return R
