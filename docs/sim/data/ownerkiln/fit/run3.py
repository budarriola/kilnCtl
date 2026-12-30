import numpy as np, sys, json
from multiprocessing import Pool
from fit import *
if __name__ == '__main__':
    names = json.loads(sys.argv[1]); v0 = json.loads(sys.argv[2]); iters = int(sys.argv[3]); mask = sys.argv[4] if len(sys.argv) > 4 else 'all'; fixed = json.loads(sys.argv[5]) if len(sys.argv) > 5 else {}; prior = json.loads(sys.argv[6]) if len(sys.argv) > 6 else None
    import os
    with Pool(int(os.environ.get('POOL', '16'))) as pool:
        v, rms, J = lm(names, v0, fixed=fixed, iters=iters, pool=pool, verbose=False, mask=mask, prior=prior)
    print('FINAL', json.dumps(names), json.dumps([float(x) for x in v]), rms)
    report(names, v, fixed)
    # parameter standard errors (rough, from J at the optimum in transformed space)
    try:
        r = residuals((names, v, fixed, mask)); s2 = r @ r / (len(r) - len(v))
        free = [i for i, n in enumerate(names) if SPACE[n][0] < v[i] < SPACE[n][1] and abs(v[i]-SPACE[n][0])>1e-9*max(1,abs(SPACE[n][1])) and abs(v[i]-SPACE[n][1])>1e-9*max(1,abs(SPACE[n][1]))]
        print('ON BOUND:', [names[i] for i in range(len(names)) if i not in free])
        J = J[:len(r)][:, free]; names = [names[i] for i in free]; v = [v[i] for i in free]
        cov = np.linalg.inv(J.T @ J) * s2; se = np.sqrt(np.diag(cov))
        corr = cov / np.outer(se, se)
        print('SE(u):', ' '.join('%s=%.3f' % (n, x) for n, x in zip(names, se)))
        hi = [(names[i], names[j], round(corr[i, j], 2)) for i in range(len(v)) for j in range(i + 1, len(v)) if abs(corr[i, j]) > 0.9]
        print('CORR>0.9:', hi)
    except Exception as e:
        print('cov failed', e)
