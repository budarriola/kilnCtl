import re,sys
rows=['size_90min_3z','size_90min_3z@fitfail','small_tau60_pwr1p5@fitfail','small_tau30_pwr0p7','size_20min_1z','small_tau60_pwr0p7']
mets=['e3y_over_worst','e3y_under_worst','e3y_mean_lo','e3y_settle_excess','e3y_p2p_excess','e3y_pooled_over_excess']
modes=['dev','carry','r1']
data={m:{} for m in modes}
for m in modes:
    for l in open(f'e3q_{m}.txt',errors='replace'):
        l=l.rstrip()
        mm=re.search(r'E3Q (?:KNOWN FAIL|STRESS REPORT|FAIL|ok)?\s*(\S+?) (e3y_\w+): ([-\d.]+) beyond',l)
        if mm and '#' not in l.split('E3Q')[1][:12]:
            data[m].setdefault((mm.group(1),mm.group(2)),float(mm.group(3)))
        mm=re.search(r'E3Q E3y (\S+)\s+(@\w+)? ?M1 \| ORACLE.*?over ([-\d.]+)\|([-\d.]+) worst-seed excess ([-\d.]+) \(worst M1 ([-\d.]+)\).*?under ([-\d.]+)\|([-\d.]+) \(excess ([-\d.]+)\); settle (\d+)\|(\d+) s \(excess (-?\d+)\)',l)
        if mm:
            name=mm.group(1)+(mm.group(2) or '')
            data[m][(name,'sum_over_worst')]=float(mm.group(5)); data[m][(name,'sum_under_worst')]=float(mm.group(9)); data[m][(name,'sum_settle_excess')]=float(mm.group(12))
for r in rows:
    for k in ['sum_over_worst','sum_under_worst','sum_settle_excess']+mets:
        v=[data[m].get((r,k)) for m in modes]
        if any(x is not None for x in v): print(f'{r:30s} {k:24s}',' | '.join('%s'%('-' if x is None else x) for x in v))
print('POOLED')
for m in modes:
    for l in open(f'e3q_{m}.txt',errors='replace'):
        if 'pooled' in l and ('over_excess' in l or 'e3y_pooled' in l): print(m,l.strip()[:200])
