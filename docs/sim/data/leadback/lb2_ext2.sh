#!/bin/bash
until [ -f /c/wt/leadb2_rows/ext_done.txt ]; do sleep 20; done
E=C:/wt/leadb2_out5/kilnctl_host_tests_sim_realexec.exe; G=C:/wt/leadb2_g3/g; cd /c/wt/leadb2_v7ftx0/docs/sim/data/leadback
for v in m0:0 m8:8 m32:32; do n=${v%%:*}; m=${v#*:}
  python lb_run.py $E $G /c/wt/leadb2_rows/fault_$n.csv --set fault --plants ok2,ok3,large --cones 6 --env LB_MODE=$m --workers 3 >/dev/null
done
echo done > /c/wt/leadb2_rows/ext2_done.txt
