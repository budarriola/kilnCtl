import json
# hot-start (DC_HOT_C), fast no-candle profile 98 and the long-run rows; run: dcrun.py <exe> rows3.json out.json
R=[]
def add(tag, env, **k): R.append(dict(tag=tag, env=env, **k))
hot=dict(RX_START_C='200', DC_HOT_C='200')
for ctm,ce in (('ct',{}),('none',{'RX_NOCT':'1'}),('shared',{'DC_CTSHARED':'1'})):
    add(f'HOT|healthy|{ctm}', dict(hot,**ce), gains='L98.txt', prof=98)
    add(f'HOT|dead|{ctm}', dict(hot,RX_FAULT='dead',RX_FAULT_T='120',**ce), gains='L98.txt', prof=98)
    add(f'COLD98|dead|{ctm}', dict(RX_FAULT='dead',RX_FAULT_T='120',**ce), gains='L98.txt', prof=98)
add('HOT|healthy|weak0.5', dict(hot,RX_FAULT='weak',RX_FAULT_FRAC='0.5',RX_FAULT_T='120'), gains='L98.txt', prof=98)
for h in (100,150): add(f'LONG|dead|start|ct|{h}h', dict(RX_FAULT='dead',RX_FAULT_T='120'), maxh=h)
json.dump(R,open('rows3.json','w'))
