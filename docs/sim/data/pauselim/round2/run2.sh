#!/bin/bash
G=C:/wt/pauselim_scratch/gr/g; P=C:/wt/pauselim_b17ski/docs/sim/data/pauselim/pl_matrix.py; L=C:/wt/pauselim_b17ski/docs/sim/data/leadback/lb_run.py
cd C:/wt/pausefix_s/out
for T in new base; do
  X=C:/wt/pausefix_s/$T/kilnctl_host_tests_sim_realexec.exe
  python $P $X $G m_$T.csv --plants ok3:0.9,ok2:1.0,ok3_1z:0.9,large:1.0,small:1.0 --cones 04,6,10 --levels 300,600,1000 --durs 60,300,1800 --workers 5 >/dev/null
  # faults: 1090 C (1000 C at cone 04), pause 30 s later, 300 and 1800 s
  for C in 6 10 04; do
   AT=1090; [ $C = 04 ] && AT=1000
   PLS="ok2:1.0 ok3 ok3_1z large_1z"; [ $C != 6 ] && PLS="ok3"
   for pl in $PLS; do pl=${pl%%:*}
    for d in 300 1800; do
     python $L $X $G f_${T}_${pl}_c${C}_$d.csv --set faultpl --plants $pl --cones $C --faults dead,weld,pulled,detached,slide03,slide1,frozen,k4 --workers 5 --env RX_FAULT_AT=$AT --env RX_PAUSE_AFTER_FAULT_S=30 --env RX_PAUSE_S=$d >/dev/null
    done
   done
  done
done
echo done > all.done
