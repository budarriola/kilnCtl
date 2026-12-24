import csv,sys,math
D='C:/wt/atrelay_90m1y6/docs/sim/data/athigh/'
F=dict(REACH_STOP=0x4000,TEST_STOP=0x80,DWELL_NONE=0x800,CP_STOP=0x01,HOLD_REFUSED=0x2000,RELAY_SKIPPED=0x10000,RELAY_BLOCKED=0x20000,RELAY_SHORT=0x80000,RELAY_LIMIT=0x100000,RELAY_WINDOW=0x200000,RELAY_TIME=0x400000,T_TEST_BUDGET=0x800000,PINNED_LOW=0x1000000)
BLOCK=0
for v in F.values(): BLOCK|=v
REQ=F['RELAY_SKIPPED']|F['RELAY_TIME']
DW=0x100; NS=0x200
def rd(n): return list(csv.DictReader(open(D+n,newline='')))
def key(r): return (r['v'],r['ctot'],r['top'],r['T_stated'])
def names(m):
    return [k for k,v in F.items() if m&v]
def gains_ok(r):
    n=0
    for z in range(3):
        k=r.get('z%d_kind'%z,'0')
        if k in ('','0'): continue
        try:
            kp=float(r['z%d_Kp'%z]);ti=float(r['z%d_Ti'%z])
        except: return False
        if not(kp>0 and ti>0 and math.isfinite(kp) and math.isfinite(ti)): return False
        n+=1
    return n>0
def classify(r,extra=0):
    if r['state']!='DONE': return 'notdone:'+r['state']
    f=int(r['flags'],16)
    b=f&BLOCK
    if b==0: return 'accepted' if gains_ok(r) else 'blocked:nogains(no flag)'
    if (b&~(REQ|extra))==0 and (f&DW) and not (f&NS) and gains_ok(r): return 'saveable'
    return 'blocked:'+'+'.join(names(b))+('' if gains_ok(r) else ' [no gains]')+('' if (f&DW) else ' [no dwell]')+(' [not soaked]' if f&NS else '')
def within(cone,t=0.35):
    try: v=[float(x) for x in cone.split('/')]
    except: return None
    return all(abs(x)<=t for x in v)
def load(main,sub):
    rows={}
    for r in rd(main): rows[key(r)]=dict(r,src=main)
    c7={key(r):r for r in rd('atswing_grid_c7.csv')} if sub else {}
    out=[]
    for k,r in rows.items():
        if r['T_stated']=='1290': continue
        if k in c7:
            n=dict(c7[k]); old=r
            same=all(n.get('z%d_%s'%(z,q))==old.get('z%d_%s'%(z,q)) for z in range(3) for q in ('kind','Kp','Ti'))
            for q in ('c6h0','c6h10','c10h0','c10h10'):
                n[q+'_cone']=old[q+'_cone'] if same else ''
                n[q+'_fin']=old[q+'_fin'] if same else ''
            n['src']='c7'; n['same']=same
            out.append(n)
        else:
            r['src']=main; r['same']=True; out.append(r)
    return out
for name,main,sub in (('main grid','athigh_main.csv',True),('x2/x3 grid','athigh_real.csv',False)):
    rows=load(main,sub)
    print('##',name,len(rows),'rows (1290 excluded)', 'c7 substituted: %d'%sum(1 for r in rows if r['src']=='c7'))
    from collections import Counter
    c=Counter(classify(r) for r in rows)
    for k,v in sorted(c.items()): print('  ',k,v)
    cb=Counter(classify(r,F['T_TEST_BUDGET']) for r in rows)
    print('  with T_TEST_BUDGET not a blocker:', dict(sorted(cb.items())))
    sav=[r for r in rows if classify(r)=='saveable']
    print('  saveable list: plant, stated, taken, flags, cone6 h10, cone10 h10, (h0), fin')
    n6=n10=nd=0
    for r in sav:
        print('   ',r['v'],r['ctot'],r['top'],'stated',r['T_stated'],'taken',r['T_taken'],'|'.join(names(int(r['flags'],16)&BLOCK)),'| c6h10',r.get('c6h10_cone') or 'n/a','| c10h10',r.get('c10h10_cone') or 'n/a','| c6h0',r.get('c6h0_cone') or 'n/a','| c10h0',r.get('c10h0_cone') or 'n/a','| src',r['src'],'| end_h',r['end_h'])
        a=within(r.get('c6h10_cone','')); b=within(r.get('c10h10_cone',''))
        if a is not None: nd+=1; n6+=bool(a)
        if b is not None: n10+=bool(b)
    print('  saveable with firing data:',nd,' cone6 h10 within .35:',n6,' cone10 h10 within .35:',n10)
    # budget-extra
    ex=[r for r in rows if classify(r)!='saveable' and classify(r,F['T_TEST_BUDGET'])=='saveable']
    ex2=[r for r in rows if classify(r)!='accepted' and classify(r,F['T_TEST_BUDGET'])=='accepted']
    print('  extra if budget not a blocker:',len(ex),'(flags relay+budget: saveable);',len(ex2),'(budget only: would be accepted)')
    # accepted-today cross check with column
    bad=[r for r in rows if r['state']=='DONE' and ((int(r['flags'],16)&BLOCK)==0)!=(r['accept_block_flags']=='no')]
    print('  column mismatch rows (accept_block_flags vs my calc):',len(bad))
    for r in rows:
        cl=classify(r)
        if cl.startswith('blocked') or cl.startswith('notdone'): pass
    bl=Counter()
    for r in rows:
        cl=classify(r)
        if cl.startswith('blocked'): bl[cl]+=1
    print('  blocked reasons:',dict(bl))
