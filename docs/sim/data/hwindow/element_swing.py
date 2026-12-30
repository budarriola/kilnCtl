"""Heating-element wire temperature swing per switching cycle (first-order wire model). Argued model, not measured.
usage: python element_swing.py   (prints the tables used in docs/sim/HWINDOW_STUDY.md; writes element_swing.csv)

Model: the wire (mass per surface area m'' = rho*c*d/4 for a round wire of diameter d) exchanges heat with the chamber at
the wall temperature T_c through an effective surface coefficient h_eff (radiation 4*eps*sigma*T^3 plus a little convection):
    tau_w = rho*c*d/(4*h_eff)          wire time constant
    dT_full = q''/h_eff                steady wire-over-chamber rise at 100 percent duty (q'' = surface load)
Wire temperature obeys  tau_w dT/dt = dT_full*u(t) - T   (T measured above the chamber), u = 1 for D*W seconds then 0.
Periodic steady state: peak-to-peak swing = dT_full*(1-e^(-D*W/tau))*(1-e^(-(1-D)*W/tau))/(1-e^(-W/tau)).
Chamber temperature is held constant (the chamber ripple is a few C in the sim, so this is the right order of approximation).
Assumptions (all argued): AWG 11 wire (d = 2.3 mm) at 3600 W / 240 V = 15 A per zone, 45.8 m of wire, surface 0.331 m2, surface load
1.09 W/cm2; rho 7100 kg/m3; c 700 J/kgK (FeCrAl, hot); emissivity 0.7. The coiled element in a groove sheds heat worse than a
straight wire, so tau_w and dT_full are both larger than this straight-wire value: tau 20 to 90 s is the sensitivity range
(owner asked 20 to 90 s). dT_full scales with 1/h_eff: for the fixed-tau rows we keep dT_full from the straight-wire h at
that chamber temperature scaled by tau_straight/tau (a worse-cooled wire has both a larger tau and a larger rise).
"""
import math, csv
SIG = 5.670e-8; EPS = 0.7
d = 2.3e-3; rho = 7100.0; c = 700.0
P = 3600.0; Rho_e = 1.45e-6 * 1.04; A = math.pi * d * d / 4
Rwire = (240.0 ** 2 / P)
L = Rwire * A / Rho_e
surf = math.pi * d * L
qpp = P / surf
print('wire length %.1f m, surface %.3f m2, surface load %.2f W/cm2' % (L, surf, qpp / 1e4))
def hrad(Tc, dT=0):
    T = Tc + 273.15 + dT / 2
    return 4 * EPS * SIG * T ** 3 + 15.0   # 15 W/m2K natural convection
def swing(W, D, tau, dTfull):
    if W <= 0: return 0
    a = 1 - math.exp(-D * W / tau); b = 1 - math.exp(-(1 - D) * W / tau); den = 1 - math.exp(-W / tau)
    return dTfull * a * b / den
wins = [2, 10, 30, 60, 120, 300]; duties = [0.2, 0.5, 0.8]; temps = [600, 1000, 1220]
out = []
print('\nStraight AWG 11 wire (tau and rise computed from h at each chamber temperature)')
for Tc in temps:
    h = hrad(Tc); tau = rho * c * d / (4 * h); dT = qpp / h
    print(' chamber %d C: h_eff %.0f W/m2K, tau_w %.1f s, full-power rise above chamber %.0f K' % (Tc, h, tau, dT))
    for D in duties:
        row = [swing(W, D, tau, dT) for W in wins]
        print('   duty %.1f  swing pp (K) at window 2/10/30/60/120/300 s: %s' % (D, ' '.join('%6.1f' % x for x in row)))
        for W, x in zip(wins, row): out.append(['straight', Tc, round(tau, 1), round(dT, 1), D, W, round(x, 2)])
print('\nSensitivity: wire tau 20 / 45 / 90 s (dT_full scaled with tau, see header)')
for Tc in temps:
    h = hrad(Tc); tau0 = rho * c * d / (4 * h); dT0 = qpp / h
    for tau in (20, 45, 90):
        dT = dT0 * tau / tau0
        for D in duties:
            row = [swing(W, D, tau, dT) for W in wins]
            print(' chamber %4d C tau %2d s dT_full %4.0f K duty %.1f: %s' % (Tc, tau, dT, D, ' '.join('%6.1f' % x for x in row)))
            for W, x in zip(wins, row): out.append(['tau%d' % tau, Tc, tau, round(dT, 1), D, W, round(x, 2)])
w = csv.writer(open('element_swing.csv', 'w', newline='')); w.writerow(['case', 'chamber_c', 'tau_s', 'dT_full_k', 'duty', 'window_s', 'swing_pp_k']); w.writerows(out)
# cold start comparison: one heat-up from 20 C per firing
print('\nFatigue weighting (argued): damage per cycle ~ swing^m. Cold start swing ~ 1200 K once per firing.')
for sw in (5, 10, 20, 40):
    for n in (500, 1000):
        for m in (2, 3, 4):
            print(' %d cycles of %2d K, m=%d: %.3f of one 1200 K cold start' % (n, sw, m, n * (sw / 1200.0) ** m))
