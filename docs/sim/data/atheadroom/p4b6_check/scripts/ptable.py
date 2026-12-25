import re,glob,os
def st(f):
    o=open(f).read()
    m=re.search(r"autotune: state (\d+) \(([\w ]+)\) flags (0x[0-9A-F]+), ended at (\d+) s.*?T_test ([\d.na-z]+) C.*?reason \"([^\"]*)\"",o)
    return m and dict(state=m[2],flags=m[3],end=int(m[4]),T=m[5],reason=m[6])
def hm(s): return "%d h %02d min"%(s//3600,(s%3600)//60)
setting={"t100":"stock","t95":"top element -5%","t90":"top -10%","t85":"top -15%","t82":"top -18%","t80":"top -20%","t78":"top -22%","t75":"top -25%","t70":"top -30%","pwr120_t80":"all x1.2, top -20% rel. mid","pwr085":"all x0.85","ramp150":"max ramp 150 C/h","ramp600":"max ramp 600","ramp900":"max ramp 900","t85_ramp150":"top -15%, ramp 150","t85_ramp600":"top -15%, ramp 600","t85_ramp900":"top -15%, ramp 900"}
rows=["case\tbracket\tlevel\tsetting\trule_fired\tfire_C\tlowered_by_C\tbase(state,T_test,end)\tnew(state,T_test,end)\tnew_ends_with\tclosest_slope_C_per_min(uc>=.95,lag>=5)\tmargin_to_-0.05\tnew_falls_below_threshold_samples"]
for f in sorted(glob.glob("prov2/*.out")):
    n=os.path.basename(f)[:-4]
    br,rest=n.split("_",1)
    lvl="default 948.5" if rest.startswith("def_") else "cone6 1222.2"
    key=rest.replace("def_","")
    stated=948.5 if rest.startswith("def_") else 1222.2
    b=st(f"provb/{n}.out"); w=st(f)
    r=open(f"prov2/{n}.r").read()
    c=re.search(r"HRDBG C RULE FIRE zone (\d) t ([\d.]+) stated ([\d.]+)",r)
    fire=c and float(c[2]); low=c and stated-fire
    ms=9;nf=0
    for l in open(f"prov2/{n}.f"):
        m=re.search(r"ph (\d+) el (\d+) z (\d) uc ([\d.]+) lag ([-\d.]+) slope_cpm ([-\d.]+) fall (\d)",l)
        if not m: continue
        uc,lag,sl=float(m[4]),float(m[5]),float(m[6])
        if m[7]=="1": nf+=1
        if uc>=0.95 and lag>=5 and sl<ms: ms=sl
    nm=w["reason"][:55] if w else ""
    if w and w["state"]=="NOT DONE" and "neighbour" in w["reason"]: nm="ABORT element weak or dead (guard)"
    def fmt(x): return f"{x['state']}, {x['T']} C, {hm(x['end'])}, {x['flags']}" if x else "-"
    rows.append("\t".join([n,br,lvl,setting.get(key,key),"yes" if c else "no",f"{fire:.1f}" if c else "-",f"{low:.0f}" if c else "-",fmt(b),fmt(w),nm,
        f"{ms:.3f}" if ms<9 else "n/a (never uc>=.95 with lag>=5)", f"{ms+0.05:+.3f}" if ms<9 else "-", str(nf)]))
open("ptable.tsv","w").write("\n".join(rows)+"\n")
print("\n".join(rows[:1]+[r for r in rows[1:] if "\tyes\t" in r]))
