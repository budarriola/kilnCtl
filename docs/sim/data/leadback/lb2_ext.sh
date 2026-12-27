#!/bin/bash
E=C:/wt/leadb2_out5/kilnctl_host_tests_sim_realexec.exe; G=C:/wt/leadb2_g3/g; cd /c/wt/leadb2_v7ftx0/docs/sim/data/leadback
for v in m0:0 m8:8 m32:32; do n=${v%%:*}; m=${v#*:}
  python lb_run.py $E $G /c/wt/leadb2_rows/seed1_$n.csv --set width --seeds 1 --changed /c/wt/leadb2_rows/changed_both.txt --env LB_MODE=$m --workers 3 >/dev/null
done
for v in m0:0 m8:8 m32:32; do n=${v%%:*}; m=${v#*:}
  python lb_run.py $E $G /c/wt/leadb2_rows/slipz_$n.csv --set width --plants ok2,ok3,large,large_wt85 --cones 6,10 --pwrs 1.0,0.9 --slips 8,12 --slipzone 0,1 --env LB_MODE=$m --workers 3 >/dev/null
done
echo done > /c/wt/leadb2_rows/ext_done.txt
