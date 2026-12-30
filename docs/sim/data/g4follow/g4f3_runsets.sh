#!/bin/bash
# usage: runsets.sh EXE TAG [extra env appended to every row]
EXE=$1; TAG=$2; XE=$3
cd /c/wt/g4follow3_23lf31/docs/sim/data/g4follow; export WT=C:/wt/g4follow3_23lf31; O=/c/wt/g4follow3_out
for s in faults:jobs_faults.txt stall:jobs_stall.txt weakp15:opt_jobs_weakp15.txt weakstart:opt_jobs_weakstart.txt dead:opt_jobs_dead.txt pert:jobs_pert.txt alt21:jobs_alt21.txt matrix:opt_jobs_matrix.txt; do
  n=${s%%:*}; j=${s##*:}
  sed "s/\r//; s/\$/ $XE/" $j > $O/jobs_${TAG}_$n.txt
  bash opt_runset.sh $EXE $O/jobs_${TAG}_$n.txt C $O/${TAG}_$n.csv $O/raw_${TAG}_$n 8 > /dev/null 2>&1
  echo done $n
done
echo finished
