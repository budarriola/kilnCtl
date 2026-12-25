import re, sys, numpy as np
def tl(p):
    rows = []
    for m in re.finditer(r"^    TL t=(\d+) ph (-?\d+) sp ([-\d.]+) \| rd ([-\d.]+) ([-\d.]+) ([-\d.]+) \| raw [-\d. ]+\| duty ([\d.]+) ([\d.]+) ([\d.]+)", open(p, errors="replace").read(), re.M):
        g = m.groups(); rows.append((int(g[0]), int(g[1]), float(g[2]), [float(g[3]), float(g[4]), float(g[5])], [float(g[6]), float(g[7]), float(g[8])]))
    return rows
def hm(s):
    m = int(round(s / 60.0)); return "%d h %02d min" % (m // 60, m % 60)
def slope(ts, ys):
    A = np.vstack([ts, np.ones(len(ts))]).T
    return np.linalg.lstsq(A, ys, rcond=None)[0][0]
def run(p, level, band=3.0, slope_lim=0.05):
    rows = tl(p)
    t = np.array([r[0] for r in rows]); ph = np.array([r[1] for r in rows])
    rd = np.array([r[3] for r in rows]); du = np.array([r[4] for r in rows])
    ts = t[ph == 3]
    print(p, "level", level, "settle", hm(ts[0]) if len(ts) else None, "to", hm(ts[-1]) if len(ts) else None)
    first = None
    for i in range(len(t)):
        if ph[i] != 3: continue
        w = (t >= t[i] - 1800) & (t <= t[i])
        if t[i] - 1800 < ts[0]: continue
        ok = True
        for k in range(3):
            if abs(np.mean(rd[(t >= t[i] - 300) & (t <= t[i]), k]) - level) > band: ok = False
            if abs(slope(t[w], rd[w, k]) * 60.0) > slope_lim: ok = False
            m10 = np.mean(du[(t >= t[i] - 600) & (t <= t[i]), k])
            if not (0.01 < m10 < 0.95): ok = False
        if ok:
            first = t[i] - 1800
            break
    print(" first 30 min window (every zone within +-%.1f C of the level, slope <= %.2f C/min, duty in (0.01, 0.95)) starts at %s" % (band, slope_lim, hm(first) if first is not None else None))
    for tt in (ts[0] + 1800, ts[0] + 3600, ts[0] + 7200, ts[-1]):
        i = np.argmin(abs(t - tt))
        print("  t=%s reading minus level %s duty %s" % (hm(t[i]), np.round(rd[i] - level, 1), du[i]))
    end = t[-1]
    # the last 3 h: reading slope and duty slope per zone
    w = (t >= end - 10800)
    for k in range(3):
        print("  zone %d last 3 h: reading slope %.3f C/min, duty (10 min mean at end %.3f) slope %.4f per h" % (k, slope(t[w], rd[w, k]) * 60, np.mean(du[(t >= end - 600), k]), slope(t[w], du[w, k]) * 3600))
    return first
if __name__ == "__main__":
    run(sys.argv[1], float(sys.argv[2]), float(sys.argv[3]) if len(sys.argv) > 3 else 3.0)
