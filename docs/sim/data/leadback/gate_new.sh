#!/bin/bash
# usage: gate_new.sh <exe> <tag> ; runs old sets
E=$1; N=$2; W=6; G=C:/wt/leadb3_scratch/g; O=C:/wt/leadb3_scratch/rows; mkdir -p $O
cd /c/wt/leadb3_pa9mco/docs/sim/data/leadback
R() { python lb_run.py $E $G $O/$1_$N.csv "${@:2}" --workers $W >/dev/null; }
R width --set width --cones 04,6,10
R seed1 --set width --seeds 1 --cones 04,6,10
R slipz --set width --plants ok2,ok3,large,large_wt85 --cones 6,10 --pwrs 1.0,0.9 --slips 8,12 --slipzone 0,1
R fault --set fault --plants ok2,ok3,large --cones 6
R new --set width --plants ok3_1z,large,small --cones 04,6,10 --pwrs 1.0,0.9,0.8,0.7 --slips 0
R nosensor --set nosensor --plants ok3,ok3_1z,large,small --cones 04,6,10 --pwrs 1.0,0.9,0.8 --slips 0
R slide1000 --set slide1000 --plants ok3,large,large_wt85,ok2_wt85 --cones 6,10 --pwrs 1.0,0.9 --faults slide01,slide02,slide03 --slipzone 0,1,2
R step --set step --plants ok2,ok3,large --cones 04,6,10 --pwrs 1.0,0.9 --slipzone 0,1,2
python lb4_brtf.py $E $O/brtf_$N.csv $W >/dev/null
echo done > $O/done_$N.txt
