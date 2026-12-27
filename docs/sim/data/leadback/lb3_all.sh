#!/bin/bash
# LEADBACK round 3 matrix driver. usage: lb3_all.sh <exe> <gains dir g> <out dir> <name> [workers]
E=$1; G=$2; O=$3; N=$4; W=${5:-4}; mkdir -p $O; cd "$(dirname "$0")"
R() { python lb_run.py $E $G $O/$1_$N.csv "${@:2}" --workers $W >/dev/null; }
R width --set width --cones 04,6,10
R seed1 --set width --seeds 1 --cones 04,6,10
R slipz --set width --plants ok2,ok3,large,large_wt85 --cones 6,10 --pwrs 1.0,0.9 --slips 8,12 --slipzone 0,1
R fault --set fault --plants ok2,ok3,large --cones 6
R new --set width --plants ok3_1z,large,small --cones 04,6,10 --pwrs 1.0,0.9,0.8,0.7 --slips 0
R nosensor --set nosensor --plants ok3,ok3_1z,large,small --cones 04,6,10 --pwrs 1.0,0.9,0.8 --slips 0
echo done > $O/done_$N.txt
