#!/usr/bin/env python3
"""Summarize sens/ (AT-HEADROOM P4 reach step 4): per case and config the T_test values (and HR-C fire levels); moved = differs from the same-noise base by more than 0.5 C."""
import os, re, sys, glob
root = sys.argv[1]
WANT = {'size_3h': 'size_3h_3z_pwr0p7', 'hold_0p86': 'hold_0p86'}
def parse(p, want=None):
    t = open(p, errors="replace").read()
    tt = []
    L = t.splitlines()
    for i, l in enumerate(L):
        m = re.match(r"\s+T_test ([\d.]+|nan) \(T\*", l)
        if m and i + 1 < len(L):
            n = re.match(r"\s+(\S+): ticks", L[i + 1])
            if n and (want is None or n.group(1) == want): tt.append(float(m.group(1)))
        m = re.match(r"autotune: state .*T_test ([\d.]+) C", l)
        if m: tt.append(float(m.group(1)))
    f = re.findall(r"HRC FIRE n=\d+ zone \d level ([\d.]+) P ([\d.]+) thr ([\d.]+)", t)
    return tt, f
cases = sorted({os.path.basename(p).split("__")[0] for p in glob.glob(os.path.join(root, "*__*.txt"))})
out = []
for c in cases:
    ref, _ = parse(os.path.join(root, c + "__base.txt"), WANT.get(c))
    out.append("== %s  base T_test %s" % (c, ref))
    for p in sorted(glob.glob(os.path.join(root, c + "__*.txt"))):
        cfg = os.path.basename(p).split("__")[1][:-4]
        tt, f = parse(p, WANT.get(c))
        if cfg.startswith("noise1_"):
            b, _ = parse(os.path.join(root, c + "__" + cfg.replace("L0.95", "base") + ".txt"), WANT.get(c))
        else: b = ref
        mv = (len(tt) != len(b)) or any(abs(x - y) > 0.5 for x, y in zip(tt, b))
        out.append("  %-22s T_test %s fire %s %s" % (cfg, tt[:12], [(a, c2) for a, bb, c2 in f][:4], "MOVED vs base" if (mv and cfg != "base" and "_base_" not in cfg) else ""))
print("\n".join(out))
