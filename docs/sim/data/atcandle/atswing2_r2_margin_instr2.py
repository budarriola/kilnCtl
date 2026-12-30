import sys
p=sys.argv[1]+'/firmware/KilnFW/App/drivers/control/autotune_engine_allzones_relay.c'
s=open(p,newline='').read()
old='w->rl_h = h > AZ_RELAY_H_FLOOR_C ? h : AZ_RELAY_H_FLOOR_C;'
assert s.count(old)==1
s=s.replace(old,old+' fprintf(stderr, "SWMRUN h=%.4f t=%.0f\\n", (double)w->rl_h, (double)w->t_test_c); /* SCRATCH */')
open(p,'w',newline='').write(s)
