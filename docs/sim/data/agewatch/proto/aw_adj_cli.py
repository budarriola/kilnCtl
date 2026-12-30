import sys, os, pickle
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import aw, agewatch
state, trace, nz, faulted, stopped = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
A = pickle.load(open(state,'rb')) if os.path.exists(state) else agewatch.Adjuster(nz)
d = aw.load_trace(trace)
zd = aw.zone_data(d, nz, tmin=300.0)
sc = A.after_firing(zd, dict(faulted=bool(faulted), stopped=bool(stopped)))
pickle.dump(A, open(state,'wb'))
print('ADJ ' + ' '.join('%.4f' % x for x in sc))
