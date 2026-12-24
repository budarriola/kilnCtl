import csv,sys
def load(p): return {x[0]:x for x in list(csv.reader(open(p)))[1:]}
for pa in sys.argv[2:]:
    a=load(sys.argv[1]); b=load(pa)
    d=[k for k in a if a[k]!=b.get(k)]
    print(pa,'rows',len(a),'differ',len(d)); 
    for k in d[:10]: print('  ',a[k],'\n  ',b[k])
