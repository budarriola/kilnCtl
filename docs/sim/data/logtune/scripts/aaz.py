import ctypes as C, numpy as np
L=C.CDLL('C:/wt/logtune_scratch/dll/aaz.dll')
class Fit(C.Structure): _fields_=[('u_inf',C.c_double),('b',C.c_double),('tau_s',C.c_double),('rms',C.c_double),('ok',C.c_bool),('at_edge',C.c_bool)]
class Dw(C.Structure): _fields_=[('nz',C.c_int),('fit',Fit*3),('u_inf',C.c_double*3),('u0',C.c_double*3),('k_i',C.c_double*3),('w_i',C.c_double*3),('u_mean',C.c_double),('soaked',C.c_bool*3),('soaked_all',C.c_bool)]
class Loss(C.Structure): _fields_=[('alpha',C.c_double),('beta',C.c_double),('t_amb_c',C.c_double),('rms',C.c_double),('ok',C.c_bool)]
dp=C.POINTER(C.c_double)
L.aaz_dwell_balance.argtypes=[C.POINTER(dp),C.c_int,C.c_int,C.c_double,C.c_double,C.c_double,dp,C.c_double,C.POINTER(Dw)]
L.aaz_dwell_balance.restype=C.c_bool
L.aaz_exp_fit_converged_with.argtypes=[dp,C.c_int,C.c_int,C.c_double,C.c_double,C.POINTER(Fit)]
L.aaz_exp_fit_converged_with.restype=C.c_bool
L.aaz_stationary.argtypes=[dp,C.c_int,C.c_double,C.c_double,C.c_double]; L.aaz_stationary.restype=C.c_bool
L.aaz_kprime.argtypes=[dp,dp,C.c_int,C.c_double,C.c_double,C.c_double,C.c_double,dp,dp,dp]; L.aaz_kprime.restype=C.c_bool
L.aaz_loss_two_point.argtypes=[C.c_double]*5+[C.POINTER(Loss)]; L.aaz_loss_two_point.restype=C.c_bool
L.aaz_loss_two_point.argtypes=[C.c_double,C.c_double,C.c_double,C.c_double,C.c_double,C.POINTER(Loss)]
L.aaz_loss_du_dt.argtypes=[C.POINTER(Loss),C.c_double]; L.aaz_loss_du_dt.restype=C.c_double
L.aaz_loss_u.argtypes=[C.POINTER(Loss),C.c_double]; L.aaz_loss_u.restype=C.c_double
def arr(x): 
    a=np.ascontiguousarray(x,dtype=np.float64); return a, a.ctypes.data_as(dp)
def dwell_one(u,t_hold,t_amb,hold_tau,dt=10.0):
    a,p=arr(u); pp=(dp*1)(p); out=Dw()
    ok=L.aaz_dwell_balance(pp,1,len(a),dt,t_hold,t_amb,None,hold_tau,C.byref(out))
    return ok,out,a
def conv_lag(tau,n,AZ_DWELL_CONV_LAG=60,FR=0.1):
    lag=AZ_DWELL_CONV_LAG
    if np.isfinite(tau) and tau>0:
        want=np.ceil(FR*tau/10.0)
        if want>lag: lag=int(n//2) if want>n/2 else int(want)
    return lag
