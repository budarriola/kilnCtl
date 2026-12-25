import re, sys, numpy as np
def load(p):
    t = open(p, errors="replace").read()
    kp = []
    for m in re.finditer(r"KP t=(\d+) ph (\d) cp_done (\d) \| z0 rd ([\d.]+) kp_use ([\d.]+) kcold ([\d.]+) kgb ([\d.]+) u_cp ([\d.]+) \| z1 rd ([\d.]+) kp_use ([\d.]+) kcold ([\d.]+) kgb ([\d.]+) u_cp ([\d.]+) \| z2 rd ([\d.]+) kp_use ([\d.]+) kcold ([\d.]+) kgb ([\d.]+) u_cp ([\d.]+) \|( TRUEHOLD at ([\d.]+): ([\d.]+) ([\d.]+) ([\d.]+))?", t):
        g = m.groups()
        kp.append(dict(t=int(g[0]), ph=int(g[1]), tm=(float(g[3]) + float(g[8]) + float(g[13])) / 3, kpu=[float(g[4]), float(g[9]), float(g[14])], kc=[float(g[5]), float(g[10]), float(g[15])], kg=[float(g[6]), float(g[11]), float(g[16])],
                       true=(None if not g[18] else [float(g[20]), float(g[21]), float(g[22])]), ttm=(None if not g[18] else float(g[19]))))
    hr = []
    for m in re.finditer(r"^HRC n=(\d+) climb_n=(\d+) (\w+) rail (\d) rd ([\d.]+) ([\d.]+) ([\d.]+) \| u ([\d.]+) ([\d.]+) ([\d.]+) \| c [\d. ]+\| r\(C/min\) ([-\d.]+) ([-\d.]+) ([-\d.]+) \| kp [\d. ]+\| h [-\d. ]+\| U ([-\d.]+) P ([-\d.]+) zone (\d) thr ([\d.]+) cnt (\d+) \| U_kcold ([-\d.]+) U_kgb ([-\d.]+)", t, re.M):
        g = m.groups()
        hr.append(dict(n=int(g[0]), tm=(float(g[4]) + float(g[5]) + float(g[6])) / 3, U=float(g[13]), P=float(g[14]), Ukc=float(g[18]), Ukg=float(g[19]), z=int(g[15]), rd=[float(g[4]), float(g[5]), float(g[6])]))
    return kp, hr
def table(p, lo=930, hi=1000, scale=1.0):
    kp, hr = load(p)
    pts = [(k["ttm"], np.mean(k["true"]) * scale, [x * scale for x in k["true"]]) for k in kp if k["true"] and k["ph"] >= 1]
    pts.sort()
    xs = [a for a, b, c in pts]; ys = [b for a, b, c in pts]; zs = np.array([c for a, b, c in pts])
    print(p)
    print("mean rd | U (kp_use) | U (kcold) | U (kgb) | true mean hold (interp) | P (top) | true top hold")
    for h in hr:
        if lo <= h["tm"] <= hi and xs[0] <= h["tm"] <= xs[-1]:
            tr = np.interp(h["tm"], xs, ys); trt = np.interp(h["tm"], xs, zs[:, 2]);
            print("%.1f | %.3f | %.3f | %.3f | %.3f | %.3f | %.3f" % (h["tm"], h["U"], h["Ukc"], h["Ukg"], tr, h["P"], trt))
if __name__ == "__main__":
    table(sys.argv[1], float(sys.argv[2]), float(sys.argv[3]), float(sys.argv[4]) if len(sys.argv) > 4 else 1.0)
