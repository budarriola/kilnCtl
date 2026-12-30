import sys, re
from atswrev2_analyze import *
def drift(path):
    d = cycles(load(path)); allv = []
    for key, zs in d.items():
        m = re.search(r"_z(\d)_r(\S+)_at(\d+)", key); z = int(m.group(1)); at = int(m.group(3)); rate = m.group(2)
        cs = [c for c in zs.get(z, []) if c[2] >= at and c[1] >= 0]
        for c in cs: allv.append((c[1], key, c[0], c[2], c[3]))
    allv.sort(reverse=True)
    print(path, "post-injection judged cycles", len(allv))
    for a in allv[:8]: print("  ", a)
    return d, allv
if __name__ == "__main__":
    for p in sys.argv[1:]: drift(p)
