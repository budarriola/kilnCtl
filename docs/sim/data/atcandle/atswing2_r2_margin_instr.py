import sys,re
root=sys.argv[1]; addmat=len(sys.argv)>2 and sys.argv[2]=='mat'
A=root+'/firmware/KilnFW/App/'
def rd(p):
    s=open(p,newline='').read(); return s.replace('\r\n','\n'), '\r\n' in s
def wr(p,s,c): open(p,'w',newline='').write(s.replace('\n','\r\n') if c else s)
p=A+'drivers/control/thermal_guard.c'; s,c=rd(p)
s=s.replace('#include <string.h>\n','#include <string.h>\nfloat g_dbg_h = 0.0f; /* SCRATCH */\n',1)
old='                    if (swing < in->relay_min_swing_c) {'
assert s.count(old)==1
s=s.replace(old,'                    fprintf(stderr, "SWM %.4f %.4f %.4f\\n", (double)swing, (double)in->relay_min_swing_c, (double)g_dbg_h); /* SCRATCH */\n'+old)
wr(p,s,c)
p=A+'drivers/control/autotune_engine_allzones_relay.c'; s,c=rd(p)
old='    g->relay_min_swing_c = az_rl_swing_bar(w);'
assert s.count(old)==1
s=s.replace(old,'    { extern float g_dbg_h; g_dbg_h = w->rl_h; } /* SCRATCH */\n'+old)
wr(p,s,c)
if addmat:
    src,_=rd('C:/wt/atcandle_60kseu/firmware/KilnFW/App/test/sim_tube_study.c')
    a=src.index('/* TEMP atcrelay study: KILN_TUBE_PART=atswmat'); b=src.index('static void part_wtop(void)')
    fn=src[a:b]
    p=A+'test/sim_tube_study.c'; s,c=rd(p)
    i=s.index('static void part_wtop(void)')
    s=s[:i]+fn+s[i:]
    old='    printf("\\ndone (%d harness checks, %d failed)\\n", g_test_count, g_test_failures);'
    assert s.count(old)==1
    s=s.replace(old,'    if (getenv("KILN_TUBE_PART") && strstr(getenv("KILN_TUBE_PART"), "atswmat")) atswmat_part();\n'+old)
    wr(p,s,c)
