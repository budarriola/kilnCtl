#!/bin/bash
# usage: gate_h1.sh <exe> <tag> [workers]
E=$1; N=$2; W=${3:-3}; G=C:/wt/leadb3_scratch/g; O=C:/wt/leadb3_scratch/rows
cd /c/wt/leadb3_pa9mco/docs/sim/data/leadback
PW=$(python -c "print(','.join(str(round(86+0.25*i,2)/100) if False else '%.4f'%((86+0.25*i)/100) for i in range(17)))")
echo $PW
python lb_run.py $E $G $O/h1_$N.csv --set width --plants ok3 --cones 6,10 --pwrs $PW --slips 0 --workers $W > /dev/null
echo done > $O/doneH1_$N.txt
