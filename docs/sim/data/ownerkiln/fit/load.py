import csv, numpy as np
def load(path="readings.csv"):
    rows=list(csv.DictReader(open(path,newline='')))
    def c(k):
        out=np.full(len(rows),np.nan)
        for i,r in enumerate(rows):
            v=r.get(k,"")
            try: out[i]=float(v)
            except: pass
        return out
    d={}
    d['t']=c('elapsed_s')
    for k in ['ch1_temp_c','safety_tc_c','ch2_temp_c','enclosure_c','power_w','ch0_temp_c']: d[k]=c(k)
    for z in range(3):
        for k in ['temp_c','setpoint_c','duty','amps','zone_amps']: d[f'z{z}_{k}']=c(f'z{z}_{k}')
        d[f'z{z}_relay']=np.array([r.get(f'z{z}_relay_on')=='True' for r in rows])
    d['columns']=set(rows[0].keys()) if rows else set()
    for i in range(3): d[f'ct{i}_amps']=c(f'ct{i}_amps')
    d['state']=np.array([r['run_state'] for r in rows])
    d['iso']=[r['time_iso'] for r in rows]
    return d
