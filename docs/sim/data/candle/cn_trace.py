import sys, os, csv, json, subprocess
exe, G, plant, gf, rate, H, st = sys.argv[1:8]; z = int(sys.argv[8]) if len(sys.argv) > 8 else 1
sys.argv = ['x', exe, G, 'o', '1', 'q']
src = open('cn_run.py').read().split("jobs = []")[0]
exec(src)
IDS = json.load(open(os.path.join(G, 'ids.json'))); pid = IDS['%s,%s,60' % (rate, H)]
ideal = (float(H) - float(st)) / float(rate) * 3600
e = dict(os.environ, RX_QUIET='1', RX_FILE=os.path.join(G, gf + '.txt'), RX_START_C=st, RX_SEED='5', RX_PROF=str(pid), RX_STOP_AT_S=str(int(ideal + 3600)), RX_SHEATH_S='60', RX_TRACE3='tr.csv')
e.update({k: str(v) for k, v in PL[plant].items()})
subprocess.run([exe], env=e, capture_output=True)
rows = [r for r in csv.DictReader(open('tr.csv')) if int(r['z']) == z]
print('ideal arrival', int(ideal)); print('t rate_ff reading node elem ware sp  P I D FF pidduty  mean_duty(60s)')
acc = []
for i, r in enumerate(rows):
    acc.append(float(r['duty']))
    if int(r['t']) % 120 == 0 and int(r['t']) <= ideal + 2400:
        m = sum(acc[-60:]) / len(acc[-60:])
        print(r['t'], r['rate_ch'], r['reading'], r['node'], r['elem'], r['ware'], r['sp'], r['p'], r['i'], r['d'], r['ff'], r['pidduty'], '%.2f' % m)
