import csv,sys,re,glob,os
def load(p):
    return {r['label']:r for r in csv.DictReader(open(p))}
def devzone(rawdir,label):
    f=os.path.join(rawdir,re.sub(r'[/ |]','_',label)+'.txt')
    for l in open(f,errors='replace'):
        m=re.match(r'^TRIP .*? t=(\d+) s .*?zone (\d) guard (\d+) ',l)
        if m and 'abort copy' in l: m=None
        if m: return int(m.group(2)),int(m.group(3)),int(m.group(1))
    return None
sets=sys.argv[1:]
tot=dict(rows=0,fault=0,conv=0,same_other=0,diff=0)
for s in sets:
    d=load('A_%s_dev.csv'%s); n=load('A_%s_new.csv'%s)
    conv=[];diff=[];devfault=0;g4=0
    for k,dr in d.items():
        nr=n[k]
        if dr['end']=='fault': devfault+=1
        same=all(dr[c]==nr[c] for c in ('end_s','hours','cone_bot','cone_mid','cone_top','peak_bot','peak_mid','peak_top'))
        if dr['end']=='fault' and nr['end']=='finshort':
            z=devzone('raw_%s_dev'%s,k)
            ok=same and z and str(z[0])==nr['fs_zone'] and z[1]==4 and z[2]==int(nr['end_s'])
            conv.append((k,z,ok))
            if dr['fault_guard']=='g4': g4+=1
        elif not (dr['end']==nr['end'] and same):
            diff.append((k,dr['end'],nr['end']))
    print(s,'rows',len(d),'dev faults',devfault,'(g4 %d)'%g4,'-> finshort',len(conv),'all identical+zone+second:',all(c[2] for c in conv),'other differences',diff)
    for c in conv: print('   ',c)
