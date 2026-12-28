#!/bin/bash
# PAUSELIM fault rows. usage: pl_faults.sh <exe> <gains g> <outdir> <tag> [plants] [cone] [ONE]
# Faults are injected at 1090 C, the pause starts 30 s later, lengths 60 300 1800 s; 3 sims at a time (run one base and one new copy at most: 6 sims total).
E=$1; G=$2; O=$3; N=$4; PL=${5:-ok3}; C=${6:-6}; mkdir -p $O; cd "$(dirname "$0")/../leadback"
for d in 60 300 1800; do
  python lb_run.py $E $G $O/f_${N}_${PL}_$d.csv --set fault --plants $PL --cones $C --faults dead,weld,pulled,detached,slide03,frozen --workers 1 \
    --env RX_FAULT_AT=1090 --env RX_PAUSE_AFTER_FAULT_S=30 --env RX_PAUSE_S=$d >/dev/null &
done
wait
echo done > $O/fdone_${N}_${PL}
