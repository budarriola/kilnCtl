import json,csv,sys
p=sys.argv[1]; out=sys.argv[2]
w=csv.writer(open(out,'w',newline=''))
w.writerow('t,state,target,ch1,ch2,mid,cj1,cj2,age2,on0,on1,on2,duty0,act0,corr0,act1,corr1,act2,corr2'.split(','))
with open(p) as f:
    for l in f:
        try:d=json.loads(l)
        except: continue
        s=d.get('status',{}); c={x['channel']:x for x in (s.get('channels') or [])}
        ct=d.get('control') or {}; z=ct.get('zones') or [{},{},{}]
        z=(z+[{},{},{}])[:3]
        w.writerow([round(d['t'],2),ct.get('state'),ct.get('target_c'),c.get(1,{}).get('temp_c'),c.get(2,{}).get('temp_c'),s.get('safety_temp_c'),c.get(1,{}).get('cj_c'),c.get(2,{}).get('cj_c'),c.get(2,{}).get('age_ms'),
          int(bool(z[0].get('relay_on'))),int(bool(z[1].get('relay_on'))),int(bool(z[2].get('relay_on'))),z[0].get('duty'),z[0].get('actual_c'),z[0].get('tc_lag_corr_c'),z[1].get('actual_c'),z[1].get('tc_lag_corr_c'),z[2].get('actual_c'),z[2].get('tc_lag_corr_c')])
