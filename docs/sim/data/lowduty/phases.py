import sys,pandas as pd
df=pd.read_csv(sys.argv[1]); df['min']=df.elapsed_s/60
g=df.groupby(['at_state','at_phase','at_sub_phase'],dropna=False).agg(first_min=('min','min'),last_min=('min','max'),n=('min','size'),z0=('z0_duty','mean'),z1=('z1_duty','mean'),z2=('z2_duty','mean'),at_duty=('at_duty','mean')).round(3).reset_index().sort_values('first_min')
g.to_csv(sys.argv[2]+'/autotune_phases.csv',index=False);print(g.to_string())
