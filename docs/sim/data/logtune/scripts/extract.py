import json,csv,sys
out=open(sys.argv[2],'w',newline='')
w=csv.writer(out)
hdr=['t','phase','flags','seg','target']
for z in range(3): hdr+= [f'z{z}_act',f'z{z}_corr',f'z{z}_duty',f'z{z}_on',f'z{z}_pidi',f'z{z}_ct']
hdr+=['ch1','ch2','safety','encl','power','lock','kpe','kie','kde','phase_chk']
w.writerow(hdr)
n=0
for line in open(sys.argv[1]):
    try: d=json.loads(line)
    except: continue
    s=d.get('status') or {}; c=d.get('control') or {}; a=d.get('autotune') or {}; e=d.get('exec') or {}
    zs=c.get('zones') or []
    ct=s.get('ct_current_a') or [None]*3
    chs={x['channel']:x.get('temp_c') for x in (s.get('channels') or [])}
    row=[d['t'],a.get('az_phase_name'),a.get('az_flags'),e.get('segment_index'),e.get('target_c')]
    cti=[1,0,2]
    for z in range(3):
        zz=zs[z] if z<len(zs) else {}
        row+=[zz.get('actual_c'),zz.get('tc_lag_corr_c'),zz.get('duty'),zz.get('relay_on'),zz.get('pid_i'),ct[cti[z]] if len(ct)>2 else None]
    z0=zs[0] if zs else {}
    row+=[chs.get(1),chs.get(2),s.get('safety_temp_c'),s.get('enclosure_temp_c'),s.get('power_w'),e.get('ramp_lock_held'),z0.get('bd_kp_effective'),z0.get('bd_ki_effective'),z0.get('bd_kd_effective'),a.get('az_phase_name')]
    w.writerow(row); n+=1
print(n)
