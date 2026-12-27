#!/bin/bash
# usage: gate_extra.sh <exe> <tag> [workers] ; new sets: H1, H2, pause
E=$1; N=$2; W=${3:-6}; G=C:/wt/leadb3_scratch/g; O=C:/wt/leadb3_scratch/rows; mkdir -p $O
cd /c/wt/leadb3_pa9mco/docs/sim/data/leadback
R() { local out=$1; shift; python lb_run.py $E $G $O/$out.csv "$@" --workers $W >/dev/null; }
PW=""; for p in 86 86.25 86.5 86.75 87 87.25 87.5 87.75 88 88.25 88.5 88.75 89 89.25 89.5 89.75 90; do PW="$PW,$(python -c "print(%s/100)" $p)"; done; PW=${PW#,}
R h1_$N --set width --plants ok3 --cones 6,10 --pwrs $PW --slips 0
for per in 120 300 600 900 1800 3500; do for dz in 0 2; do
  R h2a_${N}_p${per}_z${dz} --set width --plants ok2_wt85 --cones 10 --pwrs 1.0 --slips 5 --slipzone 2 --env RX_DROP_PERIOD_S=$per --env RX_DROP_ZONE=$dz --env RX_DROP_LEN_S=2
done; done
for sz in 0 1; do for dz in 0 1 2; do
  R h2b_${N}_s${sz}_z${dz} --set slide1000 --plants large_wt85 --cones 10 --pwrs 0.9 --faults slide02 --slipzone $sz --env RX_DROP_PERIOD_S=1800 --env RX_DROP_ZONE=$dz --env RX_DROP_LEN_S=2
done; done
for sz in 0 1; do R h2b_${N}_s${sz}_p600 --set slide1000 --plants large_wt85 --cones 10 --pwrs 0.9 --faults slide02 --slipzone $sz --env RX_DROP_PERIOD_S=600 --env RX_DROP_ZONE=$sz --env RX_DROP_LEN_S=2; done
for d in 300 600 7200 14400; do
  for c in 1105 1115 1135; do R pause_${N}_ok3_c6_${c}_${d} --set width --plants ok3 --cones 6 --pwrs 0.9 --slips 0 --env RX_PAUSE_AT_C=$c --env RX_PAUSE_S=$d; done
  for c in 1160 1168 1172; do R pause_${N}_ok2wt85_c10_${c}_${d} --set width --plants ok2_wt85 --cones 10 --pwrs 1.0 --slips 0 --env RX_PAUSE_AT_C=$c --env RX_PAUSE_S=$d; done
done
echo done > $O/doneX_$N.txt
