import json
R=[]
def add(tag, env, **k): R.append(dict(tag=tag, env=env, **k))
# healthy weaker / faster / other-size rows (no fault): power scale on ownerkiln2, fast ramp 300 C/h, small / large / weak on the variant-0 plant
for px in ('1.0','0.7','0.5','0.35'):
    for prof,gf in ((14,'L.txt'),(97,'L97.txt')):
        add(f'H2|3z|pwr{px}|p{prof}', dict(RX_PWR_X=px), gains=gf, prof=prof, maxh=80)
for px in ('1.0','0.5'):
    add(f'H2|1z|pwr{px}|p14', dict(RX_PWR_X=px, RX_ONEZONE='1'), gains='L_oz.txt', prof=14, maxh=80)
for nm,x in (('small','0.4'),('large','2.0')):
    for prof in (14,97):
        add(f'H2|v0{nm}|p{prof}', dict(RX_VARIANT='0', RX_CTOT_X=x, RX_LOSS_X=x, RX_PWR_X=x, RX_KILN_MAX=None), gains='R0.txt', prof=prof, maxh=80)
add('H2|v0weak0.6|p14', dict(RX_VARIANT='0', RX_PWR_X='0.6', RX_KILN_MAX=None), gains='R0.txt', prof=14, maxh=80)
# the same plants with a dead top zone from the start
for r in list(R):
    t=r['tag'].replace('H2','D2'); e=dict(r['env']); e.update(RX_FAULT='dead', RX_FAULT_T='120')
    if e.get('RX_ONEZONE'): e['RX_FAULT_ZONE']='0'
    R.append(dict(r, tag=t, env=e))
json.dump(R, open('rows2.json','w')); print(len(R))
