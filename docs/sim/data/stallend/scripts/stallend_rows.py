#!/usr/bin/env python3
"""STALLEND row sets (reconstructed 2026-12-27; the first study's row list was not kept). usage: stallend_rows.py <set> <out.json>
sets: healthy (98 + extras), dead, weak, h1, sweep."""
import sys, json
CONE = {'04': (14, 201), '6': (15, 211), '10': (16, 221)}  # (standard candle profile, first ramp profile 60/150/300)
def rows(name):
    R = []
    def add(tag, **k): R.append(dict(tag=tag, **k))
    if name == 'healthy':
        for c in ('6', '10'):
            for k, ramp in enumerate((60, 150, 300)):
                for br in ('low', 'nom', 'high', 'asrun'):
                    for v in (0, 1, 2): add(f'H|edge|c{c}|r{ramp}|{br}|v{v}', env={}, prof=CONE[c][1] + k, bracket=br, var=v)
        for c in ('6', '10'):
            for br in ('nom', 'high'):
                for v in (0, 1, 2): add(f'H|std|c{c}|{br}|v{v}', env={}, prof=CONE[c][0], bracket=br, var=v)
        for k, ramp in enumerate((60, 150, 300)):
            for br in ('low', 'nom', 'high'): add(f'H|away|c04|r{ramp}|{br}|v0', env={}, prof=201 + k, bracket=br, var=0)
        for br in ('low', 'nom', 'high'): add(f'H|away|std14|{br}|v0', env={}, prof=14, bracket=br)
        for c in ('04', '6'): add(f'H|away|1z|c{c}', env={'RX_ONEZONE': '1'}, gains='L_oz.txt', prof=CONE[c][0])
        # large kiln x2, no-sensor kiln, disturbed top thermocouple are separate sets in the first study
        for c in ('04', '6'):
            add(f'X|large|c{c}', env={'RX_CTOT_X': '2.0', 'RX_LOSS_X': '2.0', 'RX_PWR_X': '2.0'}, prof=CONE[c][0], maxh=100)
            add(f'X|nosensor|c{c}', env={'RX_NOCT': '1'}, prof=CONE[c][0])
            add(f'X|large1z|c{c}', env={'RX_ONEZONE': '1', 'RX_CTOT_X': '2.0', 'RX_LOSS_X': '2.0', 'RX_PWR_X': '2.0'}, gains='L_oz.txt', prof=CONE[c][0], maxh=100)
    elif name == 'dead':
        for c in ('04', '6', '10'):
            for v in range(4): add(f'D|c{c}|v{v}', env={'RX_FAULT': 'dead', 'RX_FAULT_T': '120'}, prof=CONE[c][0], var=v, maxh=100)
    elif name == 'weak':
        for px in ('0.7', '0.6', '0.5', '0.35'):
            for c in ('04', '6', '10'):
                for br in ('nom', 'low', 'high'):
                    for v in (0, 1): add(f'W|p{px}|c{c}|{br}|v{v}', env={'RX_PWR_X': px}, prof=CONE[c][0], bracket=br, var=v, maxh=100)
        for c in ('04', '10'):
            for v in (0, 1): add(f'W|small0.4|p0.35|c{c}|v{v}', env={'RX_CTOT_X': '0.4', 'RX_LOSS_X': '0.4', 'RX_PWR_X': '0.14'}, prof=CONE[c][0], var=v, maxh=100)
        for c in ('04', '6'): add(f'W|1z|p0.5|c{c}', env={'RX_ONEZONE': '1', 'RX_PWR_X': '0.5'}, gains='L_oz.txt', prof=CONE[c][0], maxh=100)
    elif name == 'h1':   # a stalled kiln that has reached its heat-work goal: cone 6 standard, power 0.88 to 0.91
        for px in ('0.88', '0.89', '0.90', '0.91'): add(f'H1|c6|p{px}|v0', env={'RX_PWR_X': px}, prof=15, maxh=200)
        add('H1|c6|p0.90|seed3', env={'RX_PWR_X': '0.90'}, prof=15, var=3, maxh=200)
        add('H1|c6|p0.90|large1z', env={'RX_PWR_X': '1.8', 'RX_CTOT_X': '2.0', 'RX_LOSS_X': '2.0', 'RX_ONEZONE': '1'}, gains='L_oz.txt', prof=15, maxh=200)
    elif name == 'sweep':  # the review's power sweep: the largest need while flat against the outcome
        for c, px, br in (('6', '0.85', 'nom'), ('04', '0.70', 'nom'), ('10', '1.0', 'high'), ('6', '0.82', 'nom'), ('6', '0.80', 'nom'), ('10', '0.90', 'nom'), ('04', '0.68', 'nom'), ('6', '0.75', 'nom'), ('10', '0.95', 'nom')):
            add(f'S|c{c}|p{px}|{br}', env={'RX_PWR_X': px}, prof=CONE[c][0], bracket=br, maxh=400)
    return R
if __name__ == '__main__':
    R = rows(sys.argv[1]); json.dump(R, open(sys.argv[2], 'w')); print(len(R))
