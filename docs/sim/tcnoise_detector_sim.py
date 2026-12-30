"""Replay the detector (tcnoise_detector.py) on RX_TCNTRACE csv files of the sim (columns t, r0..r2 reading, on0..on2 relay, 10 s rows). usage: tcnoise_detector_sim.py trace.csv ..."""
import csv, sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tcnoise_detector import detect
for f in sys.argv[1:]:
    R = list(csv.DictReader(open(f)))
    T = [float(r['t']) for r in R]
    out = []
    for z in range(3):
        temp = [float(r['r%d' % z]) for r in R]; on = [r['on%d' % z] == '1' for r in R]
        if max(temp) - min(temp) < 1 or all(on) or not any(on): out.append('z%d -' % z); continue
        first, ev = detect(T, temp, on)
        out.append('z%d %s' % (z, ('detected at %.2f h' % (first / 3600)) if first else 'none'))
    print(os.path.basename(f), '|', ' | '.join(out))
