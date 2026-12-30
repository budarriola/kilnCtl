import csv,sys
for p in sys.argv[1:]:
    rows=[r for r in csv.DictReader(open(p)) if r['label'] not in('nominal','base','ramp300')]
    n=len(rows); fin_in=fin_out=ab=cap=ref=0
    for r in rows:
        if r['end']=='fault': ab+=1
        elif r['end']=='done':
            c=[float(r[k]) for k in('cone_bot','cone_mid','cone_top')]
            if max(abs(x) for x in c)<=0.35: fin_in+=1
            else: fin_out+=1
        elif r['end']=='capped': cap+=1
        else: ref+=1
    print(p,"rows",n,"in band",fin_in,"finished out of band",fin_out,"aborted",ab,"capped",cap,"refused",ref)
