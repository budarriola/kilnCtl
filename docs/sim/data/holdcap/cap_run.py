import sys,glob,json,os,re
from concurrent.futures import ThreadPoolExecutor
import importlib.util
spec=importlib.util.spec_from_file_location('hc_run','C:/wt/holdcap_scratch/hc_run.py'); H=importlib.util.module_from_spec(spec); spec.loader.exec_module(H)
exe,out,pct=sys.argv[1],sys.argv[2],sys.argv[3]; os.makedirs(out,exist_ok=True)
fs=[f for f in glob.glob('C:/wt/holdcap_scratch/gw/g_*_6_[36]0.txt') if re.search(r'_(default|5)_',f) and 'nom' in f]
jobs=[(f,v) for f in sorted(fs) for v in (0,1,2)]
def go(j):
    f,v=j; r,o=H.fire(exe,f,'6','nom',v,{'RX_STRETCH_PCT':pct} if pct!='100' else {}); r['f']=os.path.basename(f); r['var']=v
    open(out+'/res.jsonl','a').write(json.dumps(r)+'\n'); return r
with ThreadPoolExecutor(5) as ex: list(ex.map(go,jobs))
