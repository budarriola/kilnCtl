#!/bin/bash
G=C:/wt/pauselim_scratch/gr/g; P=C:/wt/pauselim_b17ski/docs/sim/data/pauselim/pl_matrix.py
cd C:/wt/pausefix_s/out
for T in new base; do
 X=C:/wt/pausefix_s/$T/kilnctl_host_tests_sim_realexec.exe
 for d in 60 300; do
  python $P $X $G t2_${T}_$d.csv --plants ok3:0.9 --cones 6 --levels 1100,1115,1135 --durs $d --workers 3 --extra RX_PAUSE2_AFTER_S=600 --extra RX_PAUSE2_S=$d >/dev/null &
 done
 wait
done
echo done > t2.done
