import sys, json
from ev import *
exe = sys.argv[1]; name = sys.argv[2]; extra = json.loads(sys.argv[3]); brs = sys.argv[4].split(',') if len(sys.argv) > 4 else ['nom', 'high', 'asrun']
lvls = sys.argv[5].split(',') if len(sys.argv) > 5 else ['default', 'cone6']; vars_ = sys.argv[6].split(',') if len(sys.argv) > 6 else ['v0', 'p98', 'p102']
jobs = [(b, l, v) for b in brs for l in lvls for v in vars_]
res = pmap(lambda j: evaluate(exe, j[0], j[1], j[2], extra, name), jobs)
json.dump(res, open('../data/sw_%s.json' % name, 'w'))
for d in res: print(fmt(d))
acc = [d for d in res if d["kinds"] and set(d["kinds"]) <= set("123")]
print("SUMMARY %s: accepted %d/%d, mean hours of accepted %.2f" % (name, len(acc), len(res), sum(d["hours"] for d in acc) / max(1, len(acc))))
