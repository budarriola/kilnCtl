import sys,glob,os,json; sys.path.insert(0,r'C:\wt\agewatch_s')
import aw, variants as V, evalmeas as E, agewatch, numpy as np
from collections import defaultdict
def tags(pattern): return sorted(os.path.basename(p)[:-5] for p in glob.glob(os.path.join(E.OUT,pattern+'.done')))
def kiln_err(o):
    """kiln mean over measurable zones: (p, truth)"""
    if o['p'] is None: return None
    idx=[z for z,x in enumerate(o['p']) if x is not None]
    if not idx: return None
    return float(np.mean([o['p'][z][0] for z in idx])), float(np.mean([o['truth_rel'][z] for z in idx])), idx
def run_all(pattern, mode='cons'):
    res=[]
    for t in tags(pattern):
        try: rows=E.series(t)
        except Exception as e: continue
        if len(rows)<3: continue
        outs,w=E.run_watch(rows,mode)
        res.append((t,rows,outs,w))
    return res
