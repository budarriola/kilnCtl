from cls import classify
from summ import summarize
from sweep1 import names
import sys
def tab(c): return ' '.join(f"{names.get(r,r)}:{v[1]}f/{v[2]}s" for r,v in sorted(c.items(),key=lambda kv:-float(kv[0])))
for (W,X,extra) in [(120,2.0,{}),(120,1.0,{}),(120,2.0,{"KILN_E3Q_NOISE":0.6}),(120,1.0,{"KILN_E3Q_NOISE":0.6}),(120,0.5,{"KILN_E3Q_NOISE":0.6}),(30,1.0,{"KILN_E3Q_SENSOR_TAU":2}),(60,1.0,{"KILN_E3Q_SENSOR_TAU":2}),(120,2.0,{"KILN_E3Q_SENSOR_TAU":2})]:
    env={"KILN_FH_PROBE":W,"KILN_FH_X":X}; env.update(extra)
    res,out=summarize(env,None,5)
    print(f"== W{W} X{X} {extra}"); print(tab(classify(out,5)))
    print(' aborts',{k:res[k]['aborts'] for k in res if k.startswith('small_')})
    res,out=summarize(env,None,5,set_='owner')
    print(' owner',tab(classify(out,5)),{k:(v['aborts'],round(v['hours'] or 0,2)) for k,v in res.items()})
