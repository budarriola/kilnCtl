import csv,sys
rows=list(csv.DictReader(open(sys.argv[1])))
# order: plant-mode(3) x size(3) x fall(2) x rec(3) x pause(2) x noise(len)
noises=sys.argv[2].split(',')
i=0
for mode in ('1z','3z-all','3z-one'):
  for size in (-40,-70,-100):
    for fall in (10,60):
      for rec in (120,600,1800):
        for pz in (300,900):
          out=[]
          for nz in noises:
            if i>=len(rows): break
            r=rows[i];i+=1
            if r['trip_guard']: out.append('%s+%s'%(r['trip_guard'].replace('guard ','G'),r['min_after_resume']))
            elif r['fin']=='1': out.append('fin(%s)'%r['cone'])
            else: out.append('nofin')
          print(mode,size,'fall%d rec%d pause%d'%(fall,rec,pz),' | '.join(out))
