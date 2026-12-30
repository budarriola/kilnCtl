"""AGEWATCH 1c item 1: self-check of the mains and sensor model with known cases (one cone 04 firing each, plant 'small'). prints PASS/FAIL lines."""
import os, subprocess, sys, numpy as np
ROOT = os.environ.get("AW1C_ROOT", r"C:\wt\agewatch1c_r2"); EXE = os.path.join(ROOT, "exe", "aw1b.exe")
def fire(tag, env):
    d = os.path.join(ROOT, "sc"); os.makedirs(d, exist_ok=True)
    e = dict(os.environ); e.update({"AW_FILE": os.path.join(ROOT, "plants", "small.txt"), "AW_TRACE": d, "AW_TAG": tag, "AW_SERIES": "1", "AW_N": "1", "AW_CONE": "04", "AW_HOLD": "0", "AW_MAINS": "1",
        "AW_AGE_END": "0.2", "AW_AGE_N": "1", "AW_AGE_START": "0", "RX_CT_EVERY": "30"}); e.update(env)
    out = subprocess.run([EXE], env=e, capture_output=True, text=True).stdout
    a = np.genfromtxt(os.path.join(d, f"{tag}_s1_f0_ct.csv"), delimiter=",", skip_header=1)
    hours = [float(l.split(" hours ")[1].split()[0]) for l in out.splitlines() if l.startswith("AWFIRE")][0]
    return a, hours
ok = True
def check(name, cond, info):
    global ok; ok &= bool(cond); print(("PASS " if cond else "FAIL ") + name + ": " + info)
quiet = {"RX_MAINS_DRIFT": "0", "RX_MAINS_SAG": "0", "RX_CT_SD": "0", "RX_CT_RES": "0", "RX_CT_RT": "0", "AW_MAINS_FIXED": "1.0"}
a, h1 = fire("scA", quiet)
exp = 14.0 * 0.8 * a[:, 4]   # true element fraction 0.8 (20 percent weak), voltage as logged
check("current = rated x element fraction x mains voltage (no noise, no gain error)", np.max(np.abs(a[:, 2] - exp)) < 0.02, "max deviation %.4f A over %d samples (v %.3f to %.3f)" % (np.max(np.abs(a[:, 2] - exp)), len(a), a[:, 4].min(), a[:, 4].max()))
check("power fraction column = fraction x v squared", np.max(np.abs(a[:, 5] - 0.8 * a[:, 4] ** 2)) < 1e-3, "max deviation %.5f" % np.max(np.abs(a[:, 5] - 0.8 * a[:, 4] ** 2)))
a2, h2 = fire("scB", dict(quiet, AW_MAINS_FIXED="0.97"))
def duty(tag):
    d = np.genfromtxt(os.path.join(ROOT, "sc", f"{tag}_s1_f0.csv"), delimiter=",", names=True)
    m = (d["r1"] > 400) & (d["r1"] < 800); return float(np.mean(d["on1"][m]))
u1, u2 = duty("scA"), duty("scB")
check("lower mains voltage: the same climb needs more duty (power follows the square)", abs(u2 / u1 - 1.0 / 0.97 ** 2) < 0.03, "mean duty 400 to 800 C: %.3f at 1.00, %.3f at 0.97, ratio %.3f (1/0.97^2 = %.3f); firing %.2f h against %.2f h" % (u1, u2, u2 / u1, 1 / 0.97 ** 2, h1, h2))
a3, _ = fire("scC", dict(quiet, AW_GAIN_SET="1.10,0.90,1.00"))
r = [np.mean(a3[a3[:, 1] == z, 2] / (14.0 * 0.8 * a3[a3[:, 1] == z, 4])) for z in range(3)]
check("sensor gain error per zone is constant", all(abs(r[z] - g) < 1e-3 for z, g in enumerate((1.10, 0.90, 1.00))), "measured/true %.4f %.4f %.4f" % tuple(r))
a4, _ = fire("scD", {"RX_MAINS_DRIFT": "0", "RX_MAINS_SAG": "0", "RX_CT_SD": "0.15", "RX_CT_RES": "0.05", "RX_CT_RT": "0", "AW_MAINS_FIXED": "1.0"})
res = a4[:, 2] - 14.0 * 0.8 * a4[:, 4]
q = np.abs(a4[:, 2] / 0.05 - np.round(a4[:, 2] / 0.05)).max()
check("sensor noise 0.15 A rms and 0.05 A resolution", abs(np.std(res) - 0.15) < 0.02 and q < 1e-6, "sd %.3f A, off-grid %.1e" % (np.std(res), q))
a5, _ = fire("scE", {"RX_MAINS_DRIFT": "0", "RX_MAINS_SAG": "0.02", "RX_CT_SD": "0", "RX_CT_RES": "0", "RX_CT_RT": "0", "AW_MAINS_FIXED": "1.0"})
check("drop under load", a5[:, 4].mean() < 0.995 and a5[:, 4].min() >= 0.95, "mean v %.4f, min %.4f (sag 2 percent at all zones on)" % (a5[:, 4].mean(), a5[:, 4].min()))
a6, _ = fire("scF", {"AW_MAINS_FIXED": "0.97", "RX_CT_SD": "0"})
check("default model stays inside -5 / +3 percent", a6[:, 4].min() >= 0.95 and a6[:, 4].max() <= 1.03, "v %.3f to %.3f" % (a6[:, 4].min(), a6[:, 4].max()))
b = a6[(a6[:, 1] == 0)]
lo = b[b[:, 3] < 300, 2] / (14.0 * 0.8 * b[b[:, 3] < 300, 4]); hi = b[b[:, 3] > 900, 2] / (14.0 * 0.8 * b[b[:, 3] > 900, 4])
check("resistance rises with temperature (current per volt lower hot)", hi.mean() < lo.mean() - 0.01, "relative current %.4f below 300 C, %.4f above 900 C" % (lo.mean(), hi.mean()))
print("ALL PASS" if ok else "SOME FAILED"); sys.exit(0 if ok else 1)
