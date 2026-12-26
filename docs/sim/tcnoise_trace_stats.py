"""Hold statistics from RX_TCNTRACE csv files (10 s rows): over the rows of the final hold (setpoint at its run maximum, above 900 C), per zone: PID duty sd and peak-to-peak, executor reading minus true node sd, relay edges per hour (whole run).
usage: tcnoise_trace_stats.py zone trace.csv ..."""
import csv, sys, os, statistics as st
z = int(sys.argv[1])
print('| trace | hold rows | PID duty sd | PID duty p2p | reading - true node sd (C) | relay edges / h |\n|---|---|---|---|---|---|')
for f in sys.argv[2:]:
    R = list(csv.DictReader(open(f)))
    spmax = max(float(r['sp']) for r in R)
    hold = [r for r in R if float(r['sp']) >= spmax - 0.5 and spmax > 900]   # the final (peak) hold
    if not hold: print('| %s | 0 | - | - | - | - |' % os.path.basename(f)); continue
    pd = [float(r['pd%d' % z]) for r in hold]; rd = [float(r['r%d' % z]) - float(r['s%d' % z]) for r in hold]
    e = int(R[-1]['edges%d' % z]) / (float(R[-1]['t']) / 3600)
    print('| %s | %d | %.3f | %.3f | %.2f | %.0f |' % (os.path.basename(f)[6:-4], len(hold), st.pstdev(pd), max(pd) - min(pd), st.pstdev(rd), e))
