import csv,sys
for r in csv.DictReader(open(sys.argv[1])): print(r['plant'],r['pct'],r['start'],r['extra'],r['state'],r['guard'],r['trip_s'],r['trip_zone'],r['cones'])
