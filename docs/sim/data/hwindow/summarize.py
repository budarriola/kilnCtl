"""Summarise a hwindow_matrix csv per window (medians over plants/profiles). usage: python summarize.py file.csv [plant-filter e.g. v0]"""
import csv, sys, statistics as st
fn = sys.argv[1]; pf = sys.argv[2] if len(sys.argv) > 2 else None
rows = [r for r in csv.DictReader(open(fn)) if (pf is None or r['plant'] == pf)]
for w in sorted(set(int(r['window_ms']) for r in rows)):
    rr = [r for r in rows if int(r['window_ms']) == w]; done = [r for r in rr if r['end'] == 'done']
    f = lambda k, rs: [float(r[k]) for r in rs if r[k] != '']
    ons = [(int(r['ons_z0']) + int(r['ons_z1']) + int(r['ons_z2'])) / 3 for r in done if r['profile'] in ('C6H0', 'C6H10')]
    cone = [max(abs(float(r['cone_bot'])), abs(float(r['cone_mid'])), abs(float(r['cone_top']))) for r in done if r['profile'].endswith('H10')]
    h10 = [r for r in done if r['profile'].endswith('H10')]
    hs = f('hold_S_rms', h10); hm = f('hold_S_max', h10); dc = f('delivered_over_cmd', done)
    print('W %6d s: failed %2d/%2d  cone6 pulses/zone med %5.0f  |cone| (hold10) med %.2f max %.2f  hold ripple rms med %.2f max %.2f  max-dev med %.1f  delivered/cmd %.2f-%.2f' % (
        w / 1000, len(rr) - len(done), len(rr), st.median(ons) if ons else -1, st.median(cone) if cone else -1, max(cone) if cone else -1,
        st.median(hs) if hs else -1, max(hs) if hs else -1, st.median(hm) if hm else -1, min(dc) if dc else -1, max(dc) if dc else -1))
