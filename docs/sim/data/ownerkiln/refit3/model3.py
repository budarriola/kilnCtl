"""Prototype ownerkiln plant (review design). Zones 0 bottom, 1 mid, 2 top.
Nodes: per zone a hot-face node H (thin inner brick cell + elements, gets the heater power, the TC looks at it), a lumped internal mass node M,
a radial side-wall slab behind H; a planar floor slab behind H0 and a planar lid slab behind H2 (radiatively coupled to H).
Exchange H_z <-> H_z+1, leak H_z -> ambient. Backward Euler with conductances/capacities frozen at the start of each step."""
import numpy as np
from props import k_brick, cp_brick, cp_furn, RHO, SIG
D_IN, H_IN = 0.584, 0.737
R1 = D_IN / 2
A_SIDE = np.pi * D_IN * H_IN / 3
A_CAP = np.pi * D_IN ** 2 / 4
NW = 8
TA = 8.5
DEFAULT = dict(kscale=1.0, L=0.0762, M=80e3, hx=10.0, Fx=1.0, gleak=(0.0, 0.0, 0.0), floor_k=1.0, lid_k=1.0, tau=60.0,
               water=0.0, mshare=(1/3, 1/3, 1/3), eps_skin=0.6, cface=1500.0, am_per_kj=0.06, rho=RHO, hi=1.0, Ta=TA,
               plume=0.0, tc_off=(0.0, 0.0, 2.45), face_frac=0.0, wd=(1.6, 1.6, 1.6), tube_rho=2800.0, tube_lag=True, T0=None, arad=(0.0, 0.0, 0.0), mdot=0.0, beta0=0.0, hc_pl=8.0, xgrow=1.0, xg950=1.0, cs=0.0, taus=7200.0)
def edges_w(L, N=NW):
    w = np.geomspace(1.0, 5.0, N); return w / w.sum() * L
class Plant:
    def __init__(self, **kw):
        p = dict(DEFAULT); p.update(kw); self.p = p
        L = p['L']; w = edges_w(L); x = np.concatenate([[0.0], np.cumsum(w)])
        n = 0; self.iH = [0, 1, 2]; self.iM = [3, 4, 5]; n = 6
        self.slabs = []  # dict(face_node, nodes, vol, area_edges(len N+1), w, kind, kmul, hout_mul, coupled)
        Hs = H_IN / 3
        for z in range(3):
            r = R1 + x
            ae = 2 * np.pi * r * Hs
            vol = np.pi * (r[1:] ** 2 - r[:-1] ** 2) * Hs
            self.slabs.append(dict(z=z, idx=np.arange(n, n + NW), vol=vol, ae=ae, w=w, kmul=1.0, hmul=1.0, rad=False)); n += NW
        for z, km, hm in ((0, p['floor_k'], 0.6), (2, p['lid_k'], 1.3)):
            ae = np.full(NW + 1, A_CAP); vol = A_CAP * w
            self.slabs.append(dict(z=z, idx=np.arange(n, n + NW), vol=vol, ae=ae, w=w, kmul=km, hmul=hm, rad=True)); n += NW
        self.iS = [n, n + 1, n + 2]; n += 3  # slow store per zone (capacity cs x mass share, linked to the internal mass node with time constant taus); inert when cs = 0
        self.n = n
    def cap(self, T):
        p = self.p; C = np.zeros(self.n)
        for z in range(3):
            C[self.iH[z]] = p['cface']
            mz = p['M'] * p['mshare'][z]
            C[self.iM[z]] = max(mz, 1.0) * cp_furn(T[self.iM[z]]) / cp_furn(600.0)
        for z in range(3):
            C[self.iS[z]] = max(p['cs'] * p['mshare'][z], 1e-3)
        for s in self.slabs:
            C[s['idx']] = p['rho'] * cp_brick(T[s['idx']]) * s['vol']
        return C
    def build(self, T, dt):
        p = self.p; n = self.n
        A = np.zeros((n, n)); g_amb = np.zeros(n)
        def link(i, j, g):
            A[i, i] += g; A[j, j] += g; A[i, j] -= g; A[j, i] -= g
        ks = p['kscale']
        for s in self.slabs:
            idx = s['idx']; Ts = T[idx]; w = s['w']; ae = s['ae']; km = ks * s['kmul']; h = self.iH[s['z']]
            # face: H -> node0 (half cell); radiative/convective gap for floor and lid
            gh = k_brick(0.5 * (T[h] + Ts[0]), km, p['hi']) * ae[0] / (0.5 * w[0])
            if s['rad']:
                tm = 0.5 * (T[h] + Ts[0]) + 273.15
                gr = ae[0] * (5.0 + 4 * 0.8 * SIG * tm ** 3)
                gh = 1.0 / (1.0 / gh + 1.0 / gr)
            link(h, idx[0], gh)
            gm = k_brick(0.5 * (Ts[1:] + Ts[:-1]), km, p['hi']) * ae[1:-1] / (0.5 * (w[1:] + w[:-1]))
            for k in range(NW - 1):
                link(idx[k], idx[k + 1], gm[k])
            # outer: half cell + skin (convection + radiation, eps_skin)
            gl = k_brick(Ts[-1], km, p['hi']) * ae[-1] / (0.5 * w[-1])
            ts = self.skin_est(Ts[-1], gl, ae[-1], s['hmul'])
            hs = self.h_out(ts, s['hmul'])
            go = 1.0 / (1.0 / gl + 1.0 / (hs * ae[-1]))
            g_amb[idx[-1]] += go
        for z in range(3):
            h, m = self.iH[z], self.iM[z]
            mz = p['M'] * p['mshare'][z]
            tm = 0.5 * (T[h] + T[m]) + 273.15
            am = p['am_per_kj'] * mz / 1e3
            link(h, m, max(am, 1e-3) * (5.0 + 4 * 0.85 * SIG * tm ** 3))
            if p['cs'] > 0: link(self.iS[z], m, p['cs'] * p['mshare'][z] / p['taus'])
            g_amb[h] += p['gleak'][z]
            if p['arad'][z] > 0:
                g_amb[h] += p['arad'][z] * SIG * self.rad_g(T[h])
        for z in range(2):
            tm = 0.5 * (T[z] + T[z + 1]) + 273.15
            link(z, z + 1, A_CAP * (p['hx'] + p['Fx'] * 4 * SIG * tm ** 3))
        A[np.arange(n), np.arange(n)] += g_amb
        G = p['mdot']
        if G > 0 and T[0] > 600.0 and (p['xgrow'] != 1.0 or p['xg950'] != 1.0):  # extrapolation bracket: growth of the infiltration loss above 600 C scaled by xgrow, above 950 C by xgrow x xg950
            gr = p['xgrow'] * (min(T[0], 950.0) - 600.0) + p['xgrow'] * p['xg950'] * max(T[0] - 950.0, 0.0)
            G = G * (600.0 - p['Ta'] + gr) / (T[0] - p['Ta'])
        if G > 0:  # infiltration: ambient air enters the bottom zone, rises through mid and top, leaves at the top zone temperature
            A[0, 0] += G; g_amb[0] += G  # inflow at Ta enters b through g_amb*Ta
            A[1, 1] += G; A[1, 0] -= G
            A[2, 2] += G; A[2, 1] -= G
            A[np.arange(n), np.arange(n)] += 0.0
        return A, g_amb
    def rad_g(self, t):
        """(T^4 - Ta^4) / (T - Ta) in K^3 with the extrapolation knob: above 600 C the growth over the 600 C value is scaled by xgrow"""
        ak = self.p['Ta'] + 273.15
        f = lambda x: ((x + 273.15) ** 4 - ak ** 4)
        if t > 600.0 and (self.p['xgrow'] != 1.0 or self.p['xg950'] != 1.0):
            q = f(600.0) + self.p['xgrow'] * (f(min(t, 950.0)) - f(600.0)) + self.p['xgrow'] * self.p['xg950'] * (f(max(t, 950.0)) - f(950.0))
        else:
            q = f(t)
        return q / max(t - self.p['Ta'], 1e-6)
    def h_out(self, ts, hmul):
        dT = max(ts - self.p['Ta'], 0.1)
        hc = 1.42 * (dT / 0.74) ** 0.25 * hmul
        tk, ak = ts + 273.15, self.p['Ta'] + 273.15
        hr = self.p['eps_skin'] * SIG * (tk ** 4 - ak ** 4) / dT
        return hc + hr
    def skin_est(self, t3, gl, a, hmul):
        ts = self.p['Ta'] + 0.3 * (t3 - self.p['Ta'])
        for _ in range(3):
            ha = self.h_out(ts, hmul) * a
            ts = (gl * t3 + ha * self.p['Ta']) / (gl + ha)
        return ts
    def init(self, T0=None):
        T0 = self.p['T0'] if T0 is None else T0
        T = np.full(self.n, self.p['Ta'] if T0 is None else T0)
        self.water = np.zeros(self.n)
        if self.p['water'] > 0:
            for s in self.slabs:
                self.water[s['idx']] = self.p['water'] * self.p['rho'] * s['vol']
        return T
    def step(self, T, Pz, dt):
        C = self.cap(T)
        A, g_amb = self.build(T, dt)
        A[np.arange(self.n), np.arange(self.n)] += C / dt
        b = C / dt * T + g_amb * self.p['Ta']
        if self.p['beta0'] > 0:  # convective share of element heat rises to the zone above: beta0 * hc / (hc + 4 eps sigma T^3) of the zone's power
            tk = T[:3] + 273.15
            pl = self.p['beta0'] * self.p['hc_pl'] / (self.p['hc_pl'] + 4 * 0.8 * SIG * tk ** 3)
        else:
            pl = np.full(3, self.p['plume'])
        for z in range(3):
            share = Pz[z] * (1 - pl[z]) + (pl[z - 1] * Pz[z - 1] if z > 0 else 0.0) + (pl[2] * Pz[2] if z == 2 else 0.0)
            b[self.iH[z]] += share
        Tn = np.linalg.solve(A, b)
        if self.p['water'] > 0:
            wet = (self.water > 0) & (Tn > 95.0) & (Tn > T)
            if wet.any():
                e_av = C[wet] * (Tn[wet] - np.maximum(T[wet], 95.0))
                e_need = self.water[wet] * 2.26e6
                take = np.minimum(e_av, e_need)
                Tn[wet] -= take / C[wet]; self.water[wet] -= take / 2.26e6
        return Tn
def simulate(plant, t, P, dt=30.0, record=None, snap=None):
    """t: bin centres (s), P: (3, nb) W per bin. Returns TC readings (3, nb) at the bin centres (end of each step), and the state history if asked."""
    from tube import Tube
    T = plant.init()
    tc = np.full(3, plant.p['Ta'])
    W = np.full(3, plant.p['Ta'] if plant.p['T0'] is None else plant.p['T0']); B = W.copy()
    tb = Tube(plant.p['wd'], rho=plant.p['tube_rho'])
    out = np.zeros((3, len(t))); hist = []; plant.snapshot = None
    tau = plant.p['tau']
    for k in range(len(t)):
        T = plant.step(T, P[:, k], dt)
        H = T[[0, 1, 2]]
        if plant.p['tube_lag']:
            W, B = tb.step(H, W, B, dt); tc = B
        else:
            a = np.exp(-dt / tau) if tau > 0 else 0.0
            tc = H + (tc - H) * a
        out[:, k] = tc - np.array(plant.p['tc_off'])
        if record is not None and k in record: hist.append((k, T.copy()))
        if snap is not None and k == snap: plant.snapshot = (T.copy(), W.copy(), B.copy())
    return out, hist

I0_A = np.array([14.884, 14.634, 13.546]); SLOPE_A = np.array([0.000302, 0.000494, 0.000238]); VOLTS = 240.0
def closed_hold(plant, snap, t_from, t_to, sp, duty0=(0.8, 0.37, 0.8), dt=30.0, kp=0.08):
    """From a saved state of simulate(): PI control of every zone's raw reading to sp (3,) with the logged zone current x 240 V as the heater, steps of dt, to t_to. Returns duty (3, n)."""
    from tube import Tube
    T, W, B = (x.copy() for x in snap); tb = Tube(plant.p['wd'], rho=plant.p['tube_rho']); off = np.array(plant.p['tc_off'])
    I = np.array(duty0, float); ki = kp / 900.0; out = []
    for _ in range(int(round((t_to - t_from) / dt))):
        e = np.asarray(sp) - (B - off)
        I = np.clip(I + ki * e * dt, 0, 1); d = np.clip(I + kp * e, 0, 1)
        T = plant.step(T, d * (I0_A - SLOPE_A * T[:3]) * VOLTS, dt); W, B = tb.step(T[:3], W, B, dt); out.append(d.copy())
    return np.array(out).T
