import csv, numpy as np, sys
sys.path.insert(0,'.')
N=1311
def build():
    on=[np.zeros(40*N,dtype=np.uint8) for _ in range(3)]
    for r in csv.DictReader(open('real_windows_decoded.csv')):
        z=int(r['zone']); st=int(r['window_start_abs_s'])+40; w=int(r['on_s'])
        lo=max(st,0); hi=min(st+w,40*N)
        if hi>lo: on[z][lo:hi]=1
    ns=40*N//10
    sd=[]
    for z in range(3):
        s_on=on[z][:ns*10].reshape(ns,10).sum(axis=1)/10.0
        sd.append(np.array([s_on[max(0,m-5):m+1].mean() for m in range(ns)]))
    return np.array(sd)   # sd[z][m], sample m ends at abs 10(m+1)-40 ; z0 top z1 mid z2 bottom
def m_of(abs_end): return (abs_end+40)//10-1
if __name__=='__main__':
    sd=build(); print(sd.shape)
    m0=m_of(38000); print(sd[:,m0:m0+4].T*60)
