#!/bin/bash
# usage: runcand.sh NAME "ENV assigns" [JOBS]  -> $O/cand_NAME.csv (mode C with extra env on every row of JOBS, default the 35 hand-off rows)
O=/c/wt/g4true_out; N=$1; E=$2; J=${3:-$O/jobs_hand35.txt}
cd /c/wt/g4true_qpb79k/docs/sim/data/g4follow; export WT=C:/wt/g4true_qpb79k
sed "s/\$/ $E/" $J > $O/jobs_cand_$N.txt
bash opt_runset.sh C:/wt/g4true_out/rx3.exe $O/jobs_cand_$N.txt C $O/cand_$N.csv $O/rawcand_$N 12 > /dev/null 2>&1
