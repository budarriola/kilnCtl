import json,hashlib,sys
import stall
def tr(tag): return 'tr/%s.csv'%hashlib.md5(tag.encode()).hexdigest()[:12]
rows=[]
for f in ('healthy_keep','rows2_keep','fault_keep','rows3_keep'): rows+=json.load(open('res/%s.json'%f))
out=[]
for win,rise,gap in ((10800,2.0,15.0),(10800,3.0,15.0),(7200,2.0,15.0)):
    print('WIN %d s RISE<%.1f C GAP>%.0f' % (win,rise,gap))
    nfp=0
    for r in rows:
        tag=r['tag']; nz=1 if ('1z' in tag.split('|')[:2]) else 3
        try: x=stall.replay(tr(tag),nz,WIN_S=win,RISE_MAX_C=rise,GAP_MIN_C=gap)
        except Exception as e: x='err'
        r.setdefault('Aw',{})[str(win)+'_'+str(rise)]=x
        healthy=tag.startswith(('H|','H2|','HOT|healthy')) 
        if x and healthy: nfp+=1
        if x or (not healthy and 'dead' in tag and 'hot' not in tag and 'start' in tag): print('   %-32s %s  %s end %.1f fin %s'%(tag,x,'(healthy!)' if healthy else '',r.get('end_h',0),r.get('finished')))
    print('  healthy rows flagged:',nfp)
json.dump(rows,open('res/evalA.json','w'))
