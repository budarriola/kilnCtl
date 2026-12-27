"""MIDCURVE: the two-term loss curve u(T) = alpha (T - Ta) + beta (T_K^4 - Ta_K^4) (the engine's aaz_loss_t) and the candidate curves for the middle zone. Host simulation only."""
TA = 23.2
def k4(t): return (t + 273.15) ** 4
def basis(t): return t - TA, (k4(t) - k4(TA)) * 1e-9          # beta is carried scaled by 1e9 here (c[1] * 1e-9 = the real beta)
def tp(t1, u1, t2, u2):
    a1, b1 = basis(t1); a2, b2 = basis(t2); det = a1 * b2 - a2 * b1
    return (u1 * b2 - u2 * b1) / det, (a1 * u2 - a2 * u1) / det
def ev(c, t): a, b = basis(t); return c[0] * a + c[1] * b
def anchor(c, t, u): v = ev(c, t); return (c[0] * u / v, c[1] * u / v)
def clampfit(t1, u1, t2, u2):
    """the two-point refit of aaz_loss_two_point; a negative term is dropped (one-term curve through the dwell point)"""
    a, b = tp(t1, u1, t2, u2)
    if a >= 0 and b >= 0: return (a, b), "2pt"
    if b < 0: return anchor((1.0, 0.0), t2, u2), "lin"
    return anchor((0.0, 1.0), t2, u2), "rad"
def candidates(r):
    """r: one mc_trace.json row (t_cp, t_test, u_cp[3], u_inf[3]); returns {name: (alpha, beta_scaled)} for the middle zone, all anchored at the middle's dwell duty"""
    tcp, tt, ucp, uinf = r["t_cp"], r["t_test"], r["u_cp"], r["u_inf"]
    out = {}
    out["today"] = anchor((1.0, 0.0), tt, uinf[1])                         # K constant (no curve)
    ct, _ = clampfit(tcp, sum(ucp), tt, sum(uinf))
    out["C1_total_shape"] = anchor(ct, tt, uinf[1])
    ce = [clampfit(tcp, ucp[k], tt, uinf[k])[0] for k in (0, 2)]
    sh = [(c[0] / ev(c, tt), c[1] / ev(c, tt)) for c in ce]
    out["C3_ends_mean_shape"] = anchor(((sh[0][0] + sh[1][0]) / 2, (sh[0][1] + sh[1][1]) / 2), tt, uinf[1])
    out["C4_radiative"] = anchor((0.0, 1.0), tt, uinf[1])
    lin = anchor((1.0, 0.0), tt, uinf[1]); rad = anchor((0.0, 1.0), tt, uinf[1])
    out["C7_half_lin_half_rad"] = (0.5 * lin[0], 0.5 * rad[1])             # half of the dwell duty follows the linear term, half the radiative
    return out
