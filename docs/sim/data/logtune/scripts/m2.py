from runfire import *
import json,sys,os
brs=sys.argv[1].split(',')
out={}
for b in brs:
    sets={'today':'today.txt','log':'logset.txt','log_nomodel':'logset_nomodel.txt'}
    cf=f'c_{b}.txt'
    if os.path.exists(cf): sets['complete_at']=cf
    extras={'clean':None,'tc_fall8':{'KILN_TCNOISE_LEVEL':'2,8,1.5,7200,900,1'},'tc_const5':{'KILN_TCNOISE_LEVEL':'2,5,5,0,900,1'}}
    out.update(matrix(sets,[b],[14,15,16],extras,seeds=(None,1)))
json.dump(out,open(f'm2_{sys.argv[1].replace(",","_")}.json','w'),indent=1)
print(len(out))
