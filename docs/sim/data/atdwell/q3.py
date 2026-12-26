exec(open('q2.py').read().split("def exp_lsq_m")[0].replace("print(","(lambda *a,**k:None)("))
import csv
refv={0:0.7459,1:0.3247,2:0.8225}
Dc=D.copy()
for z in range(3):
    m=mask[:,z]
    if (~m).any(): Dc[~m,z]=np.interp(np.where(~m)[0],np.where(m)[0],D[m,z])
def run(start,minm,win,clean,tolpct=2.0,step=10,tol_scale=1.0):
    """first check time (min since arrival) at which all zones accept; returns (t, errors%)"""
    DD=Dc if clean else D
    for tm in range(minm,int((N-start)/6)+1,step):
        b=start+tm*6
        if b>N: break
        a=start if win is None else max(start,b-win*6)
        ok=True;us=[]
        for z in range(3):
            F=today(DD[a:b,z]); 
            if not F or not F['acc']: ok=False;break
            us.append(F['u'])
        if ok: return (b-1-0)/6.0 if False else (S[b-1]['t']-S[0]['t']).total_seconds()/60, [100*(us[z]/refv[z]-1) for z in range(3)]
    return None,None
for start_name,start in (('real dwell start 00:24',i_dw),('from arrival 22:24',0)):
  print('##',start_name)
  for minm in (30,45,60,90):
    for win in (None,90,60,45):
      for clean in (False,True):
        if win is not None and win<minm: continue
        t,e=run(start,minm,win,clean)
        print(start_name,'min',minm,'win',win,'clean',clean,'->', None if t is None else (round(t),[round(x,1) for x in e]))
