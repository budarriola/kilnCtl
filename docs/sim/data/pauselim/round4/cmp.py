import csv,sys,glob,collections
for f in sorted(glob.glob('C:/wt/pause4_s/res_*.csv')):
    d=collections.defaultdict(dict)
    for r in csv.DictReader(open(f)): d[r['key']][r['exe']]=r
    print('==',f.split('res_')[1],len(d),'rows')
    nf=nb=0
    for k,v in d.items():
        b=v.get('base',{}); n=v.get('fin',{})
        fb=b.get('state')=='FAULT'; fn=n.get('state')=='FAULT'; nb+=fb; nf+=fn
        print('%-70s base %-10s %-22s %7s %s | fin %-10s %-22s %7s %s'%(k.split('|',1)[1][:70],b.get('state'),b.get('detail'),b.get('end_h'),b.get('cones'),n.get('state'),n.get('detail'),n.get('end_h'),n.get('cones')))
    print('faults base',nb,'fin',nf)
