#!/bin/bash
# usage: opt_sanity.sh EXE OUTDIR TAG  MODEL_nom MODEL_slow MODEL_p15n   (ride-through ratio check: a HEALTHY zone forced into ride-through at 14000 s (brtf6) / 21000 s (p15n), traces compared with the healthy run)
EXE=$1; D=$2; TAG=$3; Mn=$4; Ms=$5; Mp=$6
J=${J:-C:/wt/g4opt_v4oimx/docs/sim/data/g1slow_plants}
mkdir -p $D
run() { n=$1; shift; env RX_PHASE=1 RX_QUIET=1 RX_MAX_H=30 RX_TRACE=$D/$n.csv "$@" $EXE > $D/$n.txt 2>&1; echo "$n: $(grep -a '^RESULT' $D/$n.txt)"; }
run base_nom RX_ROW=brtf6nom RX_MAX_RAMP=400 &
run base_slow RX_ROW=brtf6slow RX_MAX_RAMP=400 &
run base_p15n RX_FILE=$J/R_0_22000.txt RX_PROF=15 RX_MAX_RAMP=1000 &
wait
for z in 0 1 2; do
  run ${TAG}_nom_z$z RX_ROW=brtf6nom RX_MAX_RAMP=400 RX_RT_AT=14000 RX_RT_ZONE=$z RX_RTMODEL=$Mn &
  run ${TAG}_slow_z$z RX_ROW=brtf6slow RX_MAX_RAMP=400 RX_RT_AT=14000 RX_RT_ZONE=$z RX_RTMODEL=$Ms &
  run ${TAG}_p15n_z$z RX_FILE=$J/R_0_22000.txt RX_PROF=15 RX_MAX_RAMP=1000 RX_RT_AT=21000 RX_RT_ZONE=$z RX_RTMODEL=$Mp &
  wait
done
