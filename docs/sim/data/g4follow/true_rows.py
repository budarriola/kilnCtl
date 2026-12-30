# g4true: row classification of option C against A1. usage: python true_rows.py A1.csv DIAGC.csv RAWDIR OUT.csv
# A1.csv / DIAGC.csv: the 35 hand-off rows in mode A1 and in mode C with RX_ELDIAG=1 (rx_job output); RAWDIR holds the raw per-row text (G4TRUE_DIAG / G4TRUE_ENTER_MODEL lines).
import csv, re, sys, glob, collections
A = {r[0]: r for r in list(csv.reader(open(sys.argv[1])))[1:]}
C = {r[0]: r for r in list(csv.reader(open(sys.argv[2])))[1:]}
REF = {'brtf6slow': [1187, 1189, 1187], 'brtf6nom': [1196, 1225, 1222], 'p15n': [1215, 1219, 1218], 'p15s': [1215, 1216, 1208]}
out = csv.writer(open(sys.argv[4], 'w', newline=''))
out.writerow(['row', 'class', 'zone', 'trip_s', 'reading', 'true_S', 'true_minus_reading', 'peer_true', 'true_minus_peer', 'ct_on_A', 'ct_peer_on_A', 'ratio', 'duty_z_after', 'duty_peer_after',
              'A_cones', 'C_cones', 'C_end', 'zone_cone_A', 'zone_cone_C', 'zone_peak_above_ref_A', 'zone_peak_above_ref_C', 'rule1', 'new_over', 'cause'])
cnt = collections.Counter()
for lab in sorted(C):
    t = open(glob.glob(sys.argv[3] + '/C_' + lab.replace('|', '_').replace(' ', '_') + '.txt')[0], errors='ignore').read()
    d = re.search(r'G4TRUE_DIAG (.*)', t).group(1).split(); dd = {d[i]: d[i + 1] for i in range(0, len(d) - 1, 2)}
    m = re.search(r'G4TRUE_ENTER_MODEL ratio (\S+) follow (\S+) no_model (\S+) duty_z (\S+) duty_peer (\S+)', t).groups()
    a, c = A[lab], C[lab]; z = int(dd['z']); sch = lab.split('|')[0]
    ac = [float(x) for x in a[9:12]]; cc = [float(x) for x in c[9:12]]
    mxn, mxd, mnn, mnd = max(cc), max(ac), min(cc), min(ac)
    r1 = 'worse' if ((mxn > 0.35 and mxn > mxd + 0.35) or mnn < mnd - 0.35) else ('better' if max(abs(x) for x in cc) < max(abs(x) for x in ac) - 0.35 else 'same')
    nov = any(y > 0.35 and x <= 0.35 for x, y in zip(ac, cc))
    S = float(dd['trueS']); rd = float(dd['read']); pS = float(dd['peerS']); ratio = float(m[0])
    pk_a = float(a[6 + z]) - REF[sch][z] if sch in REF else 0; pk_c = float(c[6 + z]) - REF[sch][z] if sch in REF else 0
    if abs(float(dd['ctOn']) - float(dd['ctPeerOn'])) > 2.0 and float(dd['ctOn']) > 1.5 and float(dd['ctPeerOn']) > 1.5: cause = 'weak element, reading true (own current %.1f A against peers %.1f A)' % (float(dd['ctOn']), float(dd['ctPeerOn']))
    elif S - pS >= 40: cause = 'false-low reading, element works, zone really %.0f C above its peers%s' % (S - pS, '; model ratio %.2f above 1 adds heat' % ratio if ratio > 1.05 else '')
    elif S - pS >= 15: cause = 'false-low reading, element works, zone %.0f C above its peers (modest)' % (S - pS)
    else: cause = 'reading wrong but zone is %.0f C %s its peers: follow helps the zone' % (abs(S - pS), 'below' if S < pS else 'above')
    cnt[(r1, nov)] += 1
    out.writerow([lab, lab.split('|')[2], z, dd['t'], dd['read'], dd['trueS'], '%.0f' % (S - rd), dd['peerS'], '%.0f' % (S - pS), dd['ctOn'], dd['ctPeerOn'], m[0], m[3], m[4], ' '.join(a[9:12]), ' '.join(c[9:12]), c[1] + ' ' + c[2], a[9 + z], c[9 + z], '%.0f' % pk_a, '%.0f' % pk_c, r1, int(nov), cause])
print(cnt)
