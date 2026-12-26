import json,sys
R=json.load(open(sys.argv[1])); D={r['tag']:r for r in R}
def f(x,n=2):
    return 'NA' if x is None else (f'{x:.{n}f}' if isinstance(x,float) else str(x))
rows=[]
for tag in sorted(D):
    if not tag.endswith('|off'): continue
    on=D[tag[:-3]+'on']; off=D[tag]
    k=lambda r,key: r.get(key)
    cone=lambda r: ' '.join('%+.2f'%c for c in r.get('cone',[]))
    same = all(on.get(x)==off.get(x) for x in ['cone','total_h','trips','edges_per_h','hold_duty_sd','hold_win_sd','all_win_sd','all_pd_sd','diag','over_end'])
    mg=lambda r: (r.get('diag') or {}).get('maxlag')
    tr=lambda r: ';'.join('%s@%.2f'%(t['guard'],t['h']) for t in r.get('trip_list',[]))
    print(tag[:-4], '| cone off',cone(off),'on',cone(on),'| h',f(off.get('total_h')),f(on.get('total_h')),'| trips',off.get('trips'),on.get('trips'),tr(on),'| edges/h zone',[round(x) for x in on.get('edges_per_h',[])] ,[round(x) for x in off.get('edges_per_h',[])],'| holdwinsd',f(off.get('hold_win_sd'),3),f(on.get('hold_win_sd'),3),'pdsd',f(off.get('hold_duty_sd'),3),f(on.get('hold_duty_sd'),3),'pdabsdiff',f(off.get('hold_pd_absdiff'),4),f(on.get('hold_pd_absdiff'),4),'allwin',f(off.get('all_win_sd'),3),f(on.get('all_win_sd'),3),'| lag',mg(off),mg(on),'| IDENT' if same else '')
