import csv, collections, sys
sys.path.insert(0,'C:/wt/leadb3_pa9mco/docs/sim/data/leadback')
O='C:/wt/leadb3_scratch/rows/'
T={r['key']:r for r in csv.DictReader(open(O+'post270_tip.csv'))}
N={r['key']:r for r in csv.DictReader(open(O+'post270_new.csv'))}
def cones(r):
    try: return [float(x) for x in r['cones'].split('/')]
    except Exception: return None
cnt=collections.Counter(); diff=[]
for k,t in T.items():
    n=N.get(k)
    if not n: cnt['missing']+=1; continue
    cnt['rows']+=1
    cnt['tip_'+t['state']]+=1; cnt['new_'+n['state']]+=1
    same=(t['state'],t['detail'],t['end_h'],t['cones'])==(n['state'],n['detail'],n['end_h'],n['cones'])
    if same: cnt['same']+=1
    else:
        cnt['changed']+=1; diff.append((k,t,n))
    if n['state']=='FAULT' and t['state']!='FAULT': cnt['NEWFAULT']+=1
    if t['state']=='FAULT' and n['state']!='FAULT': cnt['faultgone']+=1
    cn=cones(n); ct=cones(t)
    # zones over +0.35 on a zone whose thermocouple is right is not separable here (the fault zone is misread); report max zone cone
    if cn and max(cn)>0.35 and not (ct and max(ct)>0.35): cnt['NEWOVER']+=1
print(dict(cnt))
for k,t,n in diff[:60]: print(k,'|',t['state'],t['detail'][:22],t['trip_h'],t['cones'],'|',n['state'],n['detail'][:22],n['trip_h'],n['cones'])
