import re,glob,os
rows=[]
for v in ["base","new"]:
  for br in ["low","nom","high","asrun"]:
    for ct in ["on","off"]:
      f=f"res/{v}_{br}_{ct}/rows_summary.txt"
      for l in open(f):
        if "SHADOW" in l: continue
        m=re.search(r"AUTOTUNE (cone 6|default) level.*?kinds returned (\S+) \| (DONE|NOT DONE), (.*?), T_test (\S+) C, peak.*?flags (0x[0-9A-F]+) \[([^\]]*)\].*?storable: (no|on request|automatic)",l)
        if m:
          rows.append((br,ct,m[1] if m[1]=="default" else "cone6",v,m[3],m[4],m[5],m[6],m[7],m[2],m[8]))
import collections
d=collections.OrderedDict()
for r in rows: d[(r[0],r[1],r[2],r[3])]=r
out=["bracket\tsensors\tlevel\tbuild\tstate\ttime\tT_test_C\tflags\tflag_names\tkinds\tsaveable"]
for br in ["low","nom","high","asrun"]:
  for ct in ["on","off"]:
    for lv in ["cone6","default"]:
      for v in ["base","new"]:
        r=d[(br,ct,lv,v)]; out.append("\t".join(r[:3]+(r[3],)+r[4:]))
open("cells.tsv","w").write("\n".join(out)+"\n")
print("\n".join(out))
# compare
print()
for br in ["low","nom","high","asrun"]:
  for ct in ["on","off"]:
    for lv in ["cone6","default"]:
      b=d[(br,ct,lv,"base")]; n=d[(br,ct,lv,"new")]
      same = b[4:]==n[4:]
      print(br,ct,lv,"IDENT" if same else "CHANGED", "base saveable:",b[10],"new:",n[10], "" if same else f"| {b[5]} {b[6]}C -> {n[5]} {n[6]}C")
