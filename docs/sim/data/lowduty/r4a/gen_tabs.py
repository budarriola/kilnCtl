import re,collections
# end-of-phase meas diff ranges and first divergence per (row,who)
D=collections.OrderedDict()
for l in open('md_div.txt').read().split('\n')[1:]:
    p=l.split(' ; ')
    if len(p)<4: continue
    row,who,z=p[0],p[1],p[2]
    d=D.setdefault((row,who),{'fo':[],'ft':[],'ph':collections.defaultdict(list)})
    for x in p[3:]:
        m=re.match(r'first diff on-time t=(\d+) \((\w+)\)',x)
        if m: d['fo'].append(int(m.group(1)))
        m=re.match(r'first >0.5 C true diff t=(\d+) \((\w+)\) ([+-][\d.]+) C',x)
        if m: d['ft'].append((int(m.group(1)),float(m.group(3))))
        m=re.match(r'([\w ]+?): len (\d+) vs (\d+) s, meas diff at own end ([+-][\d.]+) C',x)
        if m: d['ph'][m.group(1)].append(float(m.group(4)))
def rng(v):
    lo,hi=min(v),max(v)
    return f'{lo:+.1f}' if abs(hi-lo)<0.05 else f'{lo:+.1f} to {hi:+.1f}'
print('| row | first rendered on-time difference (s) | first true-temperature difference above 0.5 C (s, C) | ramp1 end | hold600 end | ramp2 end | final hold end |\n|---|---|---|---|---|---|---|')
for (row,who),d in D.items():
    ft=min(d['ft']) if d['ft'] else None
    print(f"| {row} {who} | {min(d['fo'])} (ramp1) | {ft[0]} s, {ft[1]:+.1f} C | "+' | '.join(rng(d['ph'][k]) for k in ['ramp1','hold600','ramp2','final hold'])+' |')
print()
# windows
W=collections.OrderedDict()
for l in open('md_windows.txt').read().split('\n')[2:]:
    p=l.split('|')
    row,who,z,ph=p[0],p[1],p[2],p[3]
    if ph!='ramp1' and ph!='hold600': continue
    d=W.setdefault((row,who,ph),[])
    d.append(p)
def rg(vals,fmt='%g'):
    vals=[float(v) for v in vals]; lo,hi=min(vals),max(vals)
    return fmt%lo if lo==hi else (fmt%lo)+' to '+(fmt%hi)
print('| row, phase | windows per zone | below 1/6: dev | below 1/6: carry | pure carry pulses (count, kJ) | added by carry (kJ, share of phase energy) | pulses with measured at or above setpoint (count, kJ) |\n|---|---|---|---|---|---|---|')
for (row,who,ph),L in W.items():
    wn=rg([x[4].split('/')[1] for x in L]); 
    print(f"| {row} {who} {ph} | {rg([x[4].split('/')[0] for x in L])} (dev {wn}) | {rg([x[7] for x in L])} ({rg([x[8] for x in L],'%.0f')} %) | {rg([x[5] for x in L])} ({rg([x[6] for x in L],'%.0f')} %) | {rg([x[9] for x in L])}, {rg([x[10] for x in L],'%.1f')} | {rg([x[11] for x in L],'%.1f')}, {rg([x[12] for x in L],'%.1f')} % of {rg([x[13] for x in L],'%.0f')} kJ | {rg([x[15] for x in L])}, {rg([x[16] for x in L],'%.1f')} |")
