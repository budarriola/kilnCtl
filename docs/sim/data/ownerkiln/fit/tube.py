"""Port of sim_plant.c SIM_TUBE_TWO_STAGE (tube wall W, junction bead B), vectorised over zones."""
import numpy as np
SIG = 5.670374e-8
def cp_cer(t): return 1200.0 - 425.0 * np.exp(-np.maximum(t, -50.0) / 300.0)
def cp_wire(t): return 450.0 + 0.15 * np.maximum(t, 0.0)
def k_air(t): return 0.0263 * (np.maximum(t + 273.15, 200.0) / 300.0) ** 0.8
class Tube:
    def __init__(self, wd_mm, od_mm=13.0, wall_mm=2.0, rho=2800.0, eps=0.7, hconv=6.0, weps=0.6):
        self.wd = np.asarray(wd_mm, float) * 1e-3; self.od = od_mm * 1e-3; self.wall = min(wall_mm * 1e-3, 0.45 * self.od)
        self.rho, self.eps, self.hconv, self.weps = rho, eps, hconv, weps
    def cw(self, t):
        ro = 0.5 * self.od; ri = ro - self.wall
        return self.rho * cp_cer(t) * (ro * ro - ri * ri) / (2 * ro)
    def cb(self, t): return 8700.0 * cp_wire(t) * self.wd / 4.0
    def h_out(self, s, w):
        sk, wk = s + 273.15, w + 273.15
        return self.hconv + SIG * self.eps * (sk * sk + wk * wk) * (sk + wk)
    def h_in(self, w, b):
        di = self.od - 2 * self.wall; ratio = np.maximum(di / self.wd, 1.05)
        wk, bk = w + 273.15, b + 273.15
        return 2 * k_air(0.5 * (w + b)) / (self.wd * np.log(ratio)) + SIG * self.weps * (wk * wk + bk * bk) * (wk + bk)
    def step(self, S, W, B, dt):
        tw = self.cw(W) / self.h_out(S, W); tb = self.cb(B) / self.h_in(W, B)
        n = int(np.clip(np.ceil(dt / (0.25 * np.min(np.minimum(tw, tb)))), 1, 400)); h = dt / n
        for _ in range(n):
            tw = self.cw(W) / self.h_out(S, W)
            W = W + (S - W) * (1 - np.exp(-h / tw))
            tb = self.cb(B) / self.h_in(W, B)
            B = B + (W - B) * (1 - np.exp(-h / tb))
        return W, B
    def tau(self, t):
        return self.cw(t) / self.h_out(t, t), self.cb(t) / self.h_in(t, t)
if __name__ == '__main__':
    for wd in (0.5, 1.0, 1.6, 3.26):
        tb = Tube([wd] * 3)
        print(wd, [(T, *[round(float(np.atleast_1d(x)[0]), 1) for x in tb.tau(T)]) for T in (20, 120, 300, 600, 1000)])
