import json,sys
for r in json.load(open(sys.argv[1])):
    g12=[t for t,s in r['ev'] if 'G12' in s]
    rel=[(t,s.split()[-1] if 'release' in s else '') for t,s in r['ev'] if 'weak-zone release' in s]
    print('%-34s end %5.1fh fin %s flt %s trip %-12s G12 %-14s A %-22s B %-14s cone %s'%(r['tag'], r.get('end_h',-1), r.get('finished'), r.get('faulted'), str([(t['h'],t['g']) for t in r['trips_l']][:1]), str(g12[:3]), str(r.get('A')), str(r.get('B')), r.get('cone')), r.get('refused',''), r.get('replay_err',''))
