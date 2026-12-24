#!/bin/bash
cd /c/wt/g4true_qpb79k/docs/sim/data/g4follow; export WT=C:/wt/g4true_qpb79k; O=/c/wt/g4true_out
for s in faults:jobs_faults.txt stall:jobs_stall.txt weakp15:opt_jobs_weakp15.txt weakstart:opt_jobs_weakstart.txt dead:opt_jobs_dead.txt pert:jobs_pert.txt alt21:jobs_alt21.txt matrix:opt_jobs_matrix.txt; do
  n=${s%%:*}; j=${s##*:}
  sed 's/\r//; s/$/ RX_ELIG=128 RX_ELP=30,25,10,-0.1,10,1.5,20,1.5,0.85,0,0/' $j > $O/jobs_E_$n.txt
  bash opt_runset.sh C:/wt/g4true_out/rx3.exe $O/jobs_E_$n.txt C $O/E_$n.csv $O/rawE_$n 12 > /dev/null 2>&1
done
echo finished
