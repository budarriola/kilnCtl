"""TCFILT: measured facts of the real log (poll.jsonl -> real.csv by extract_real.py). MEASURED on the owner's kiln."""
import csv, sys, datetime, statistics as st
R = list(csv.DictReader(open(sys.argv[1])))
def f(r, k):
    try: return float(r[k])
    except: return float('nan')
T = [f(r, 't') for r in R]
def hh(t): return datetime.datetime.fromtimestamp(t, datetime.timezone.utc).strftime('%m-%d %H:%M')
print('rows', len(R), hh(T[0]), 'to', hh(T[-1]), '(UTC; local = UTC-8)')
def win(a, b): return [i for i, t in enumerate(T) if a <= hh(t) < b]
def trend(v, idx, half=45):
    out = {}
    for i in idx:
        w = [v[k] for k in range(max(0, i - half), min(len(v), i + half + 1))]
        out[i] = st.median(w)
    return out
for name, a, b in [('hold 00:00-01:30 local', '12-26 08:00', '12-26 09:30'), ('after box opened 01:40-02:13 local', '12-26 09:40', '12-26 10:14')]:
    idx = win(a, b)
    print('\n==', name, len(idx), 'rows')
    for ch in ('ch1', 'ch2', 'mid'):
        v = [f(r, ch) for r in R]
        tr = trend(v, idx)
        d = [v[i] - tr[i] for i in idx]
        print(' %-4s mean %.1f C  spread around 15-min median: sd %.2f, p2p %.1f, max|d| %.1f' % (ch, st.mean(v[i] for i in idx), st.pstdev(d), max(d) - min(d), max(abs(x) for x in d)))
    cj1 = [f(R[i], 'cj1') for i in idx]; cj2 = [f(R[i], 'cj2') for i in idx]
    print(' cold junction ch1 %.1f..%.1f  ch2 %.1f..%.1f' % (min(cj1), max(cj1), min(cj2), max(cj2)))
    on = [R[i]['on0'] == '1' for i in idx]; print(' top relay edges per hour', round(sum(1 for a_, b_ in zip(on, on[1:]) if a_ != b_) / (len(idx) * 10.5 / 3600), 1))
    # raw two-level: ch2 level on vs off after removing mid trend
    v2 = [f(r, 'ch2') for r in R]; vm = [f(r, 'mid') for r in R]
    t2 = trend(v2, idx)
    don = [v2[i] - t2[i] for i in idx if R[i]['on0'] == '1']; doff = [v2[i] - t2[i] for i in idx if R[i]['on0'] == '0']
    if don and doff: print(' ch2 minus its trend: relay ON mean %+.2f (n %d), relay OFF mean %+.2f (n %d)' % (st.mean(don), len(don), st.mean(doff), len(doff)))
    # edge steps
    up, dn = [], []
    for i in idx:
        if i == 0: continue
        d = v2[i] - v2[i - 1]
        if R[i]['on0'] == '1' and R[i - 1]['on0'] == '0': up.append(d)
        if R[i]['on0'] == '0' and R[i - 1]['on0'] == '1': dn.append(d)
    for nm, x in (('on edge (closes)', up), ('off edge (opens)', dn)):
        if x: x2 = sorted(x); print(' ch2 step at %s: n %d median %+.1f mean %+.1f min %+.1f max %+.1f' % (nm, len(x), x2[len(x2) // 2], st.mean(x), x2[0], x2[-1]))
