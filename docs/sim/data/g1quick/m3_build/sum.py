import csv,glob
rows={}
for mode in('dev','m3'):
  for ph in(0,100,200,300,450,600):
    for r in csv.DictReader(open(f'C:/wt/g1qm3_scratch/sw_{mode}_{ph}.csv',encoding='utf-8-sig')):
      if r['ct']!='off':continue
      rn='ramp300' if r['row'].startswith('300') else '1150'
      rows[(mode,ph,r['plant'],rn)]=(r['time_s'],r['true_field_c'],r['guard'])
for rn in('ramp300','1150'):
  print('ROW',rn)
  worst=0;sd=sm=0;n=0
  for ph in(0,100,200,300,450,600):
    for pl in('3z-bare','3z-tube0','3z-tubeT','3z-fixed60','1z-bare','1z-tube0'):
      d=rows.get(('dev',ph,pl,rn));m=rows.get(('m3',ph,pl,rn))
      if not d or not m or not d[0] or not m[0]: print(ph,pl,d,m);continue
      ratio=int(m[0])/int(d[0]);worst=max(worst,ratio);sd+=int(d[0]);sm+=int(m[0]);n+=1
      print(ph,pl,'dev',d[0],'m3',m[0],'field',m[1],m[2])
  print('worst ratio m3/dev',round(worst,3),'mean dev',sd/n,'mean m3',sm/n)
