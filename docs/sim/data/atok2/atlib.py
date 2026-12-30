import os, re, subprocess, sys, json
from concurrent.futures import ThreadPoolExecutor
BASE = {"KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "4", "KILN_TUBE_REAL_STOP": "1", "KILN_G1AT_ATONLY": "1",
        "KILN_TUBE_KILNMAX": "1355", "KILN_TUBE_CT": "1", "KILN_ATHIGH_RELIEF": "1"}
VAR = {"v0": {}, "p98": {"KILN_TUBE_PWR": "0.98"}, "p102": {"KILN_TUBE_PWR": "1.02"}}
def run(exe_dir, bracket, level, var="v0", extra=None, tl=True, timeout=3600):
    e = dict(os.environ); e.update(BASE); e["KILN_OWNERKILN_BRACKET"] = bracket
    if level == "cone6": e["KILN_TUBE_TTEST"] = "1222.2"
    e.update(VAR[var]);
    if tl: e["KILN_TUBE_TL"] = "1"
    if extra: e.update(extra)
    p = subprocess.run([os.path.join(exe_dir, "kilnctl_host_tests_sim_tube_study.exe")], capture_output=True, text=True, env=e, timeout=timeout)
    return p.stdout
def parse(o):
    r = {}
    m = re.search(r"autotune: state (\d+) \(([\w ]+)\) flags (0x[0-9A-Fa-f]+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+) C, dwell (\d+) s, peak (\d+) C, reason \"(.*?)\"", o)
    if m: r.update(state=m.group(2), flags=m.group(3), hours=float(m.group(5)), ttest=float(m.group(6)), dwell_s=int(m.group(7)), reason=m.group(9))
    m = re.search(r"phases: (.*)", o)
    if m: r["phases"] = m.group(1)[:160]
    r["zones"] = re.findall(r"result zone (\d) \((\w+)\): kind (\d) flags (0x[0-9A-Fa-f]+) K ([\w.+-]+) C tau ([\w.+-]+) s L ([\w.+-]+) s .*?Kp ([\w.+-]+) Ti ([\w.+-]+) s", o)
    m = re.search(r"RXGAINS (.*)", o); r["gains"] = m.group(1)[:200] if m else None
    r["trips"] = re.search(r"guard trips during the autotune.*?: (\d+)", o).group(1) if re.search(r"guard trips during the autotune.*?: (\d+)", o) else "?"
    return r
TL = re.compile(r"TL t=(\d+) ph (-?\d+) sp ([\d.]+) \| rd ([\d.]+) ([\d.]+) ([\d.]+) \| raw ([\d.]+) ([\d.]+) ([\d.]+) \| duty ([\d.]+) ([\d.]+) ([\d.]+)")
def tl_rows(o):
    out = []
    for m in TL.finditer(o):
        g = m.groups(); out.append((int(g[0]), int(g[1]), float(g[2]), [float(x) for x in g[3:6]], [float(x) for x in g[6:9]], [float(x) for x in g[9:12]]))
    return out
def settle_summary(o, band=1.5):
    """settle phase (ph 3): start, per-zone mean offset of 5-min mean reading, fraction of samples out of band, duty at end"""
    rows = tl_rows(o); s = [r for r in rows if r[1] == 3]
    if not s: return None
    t0 = s[0][0]; tt = s[0][2]
    res = {"t0": t0, "len_h": (s[-1][0] - t0) / 3600.0, "target": tt}
    n = len(s)
    for z, nm in enumerate(("bot", "mid", "top")):
        # 5 min mean (10 samples at 30 s) of raw reading
        xs = [r[3][z] - tt for r in s]
        m5 = [sum(xs[max(0, i - 9):i + 1]) / len(xs[max(0, i - 9):i + 1]) for i in range(n)]
        out_t = sum(1 for v in m5 if abs(v) > band) * 30 / 3600.0
        res[nm] = {"out_h": round(out_t, 2), "end_off": round(m5[-1], 2), "min": round(min(m5[20:]), 2) if n > 20 else None, "max": round(max(m5[20:]), 2) if n > 20 else None, "duty_end": round(s[-1][5][z], 3)}
    # time when all in band simultaneously
    allin = None
    for i in range(n):
        if all(abs(sum(r[3][z] - tt for r in s[max(0, i - 9):i + 1]) / len(s[max(0, i - 9):i + 1])) <= band for z in range(3)):
            allin = (s[i][0] - t0) / 3600.0; break
    res["first_all_in_h"] = allin
    return res
def pmap(fn, items, n=8):
    with ThreadPoolExecutor(n) as ex: return list(ex.map(fn, items))
