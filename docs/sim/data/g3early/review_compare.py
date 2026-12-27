import csv,collections,os
HERE=os.path.dirname(os.path.abspath(__file__))
'''Compares review_weld_{dev,author,final}.csv (g3early_review_weld.py output of the d209b4093 build, the author's 93817b4c6 build and the final build): per row the guard, the delay after the weld, the true node temperature at the trip, the true peak. Rows where dev false-trips before the weld are excluded.'''
def L(n): return [r for r in csv.DictReader(open(os.path.join(HERE,'review_weld_%s.csv'%n)))]
B,A,N=L('dev'),L('author'),L('final')
def v(r):
    if r['trip_guard']: return [r['trip_guard'].replace('guard ','g').replace('Pico ','P'),(int(r['delay_s']) if r['delay_s']!='' else -1),float(r['trip_trueC'] or 'nan'),float(r['peak_trueC'] or 'nan')]
    return ['none',10**9,float('nan'),float(r['peak_trueC'] or 'nan')]
S=collections.Counter(); rows=[]
for b,a,n in zip(B,A,N):
    k=(b['plant'],b['scen'],b['inj'],b['zone'],b['ct']); vb,va,vn=v(b),v(a),v(n)
    if vb[1]<0: S['base_false_trip_before_weld']+=1
    if va[1]<0: S['auth_false']+=1
    if vn[1]<0: S['now_false']+=1
    if vb[1]<0: continue
    S['comparable']+=1
    if vn[1]>vb[1]: S['now_later_than_base']+=1
    if vn[1]==vb[1] and vn[0]==vb[0]: S['now_same_as_base']+=1
    if vn[1]<vb[1]: S['now_earlier']+=1
    if va[1]>vb[1]: S['auth_later_than_base']+=1
    if vn[1]>va[1]: S['now_later_than_auth']+=1
    if vn[1]<va[1]: S['now_earlier_than_auth']+=1
    if vn[0]=='none': S['now_no_trip']+=1
    if va[0]=='none': S['auth_no_trip']+=1
    if vb[0]=='none': S['base_no_trip']+=1
    rows.append((k,vb,va,vn))
print(dict(S))
def f(v): return 'none(peak %.0f)'%v[3] if v[0]=='none' else f"{v[0]} {v[1]}s {v[2]:.0f}C"
print('--- rows still later than base on now (base | auth | now)')
for k,b,a,n in rows:
    if n[1]>b[1]: print(k,'|',f(b),'|',f(a),'|',f(n))
print('--- rows now earlier than auth')
for k,b,a,n in rows:
    if n[1]<a[1]: print(k,'|',f(b),'|',f(a),'|',f(n))
