import numpy as np
SIG = 5.670e-8
# K-23 class insulating firebrick, PRIOR curves (see DESIGN.md for sources). k in W/mK at mean temperature C.
K_T = np.array([0.0, 200.0, 400.0, 600.0, 800.0, 1000.0, 1200.0, 1400.0])
K_V = np.array([0.110, 0.120, 0.135, 0.150, 0.165, 0.185, 0.205, 0.225])
def k_brick(T, scale=1.0, hi=1.0):
    k = np.interp(T, K_T, K_V)
    if hi != 1.0:
        k600 = np.interp(600.0, K_T, K_V)
        k = np.where(T > 600.0, k600 + hi * (k - k600), k)
    return scale * k
CP_T = np.array([0.0, 200.0, 400.0, 600.0, 800.0, 1000.0, 1400.0])
CP_V = np.array([820.0, 930.0, 1000.0, 1050.0, 1090.0, 1120.0, 1160.0])
def cp_brick(T):
    return np.interp(T, CP_T, CP_V)
RHO = 500.0
# cordierite / mullite kiln furniture cp (J/kgK)
FCP_V = np.array([750.0, 900.0, 1000.0, 1060.0, 1100.0, 1130.0, 1170.0])
def cp_furn(T):
    return np.interp(T, CP_T, FCP_V)
