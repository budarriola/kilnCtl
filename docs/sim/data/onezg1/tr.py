import csv,sys
rows=list(csv.DictReader(open(sys.argv[1])))
a=int(sys.argv[2]); b=int(sys.argv[3]); st=int(sys.argv[4])
for r in rows:
    t=int(float(r['t']))
    if a<=t<=b and t%st==0: print(t,'sp',r['sp'],'lock',r['lock'],'m0',r['m0'],'s0',r['s0'],'d0',r['d0'],'ct',r['ct0'])
