#!/bin/bash
# Q1 oracle sweep: constant multiplier on the climb part (and hold part) of the FF below 250 C, 3-zone ownerkiln nom, 90 C hold, 60 and 150 C/h
cd "$(dirname "$0")"
EXE=${EXE:-C:/wt/lowtempff_scratch/build/kilnctl_host_tests_sim_realexec.exe}
export LHE_SCRATCH=${LHE_SCRATCH:-/c/wt/lowtempff_scratch}
export KILN_OWNERKILN_BRACKET=nom RX_VARIANT=3 RX_KILN_MAX=1355 KILN_TUBE_KILNMAX=1355
P=../ownerkiln/rows_r6/rxfile_fire_nom_cton.txt
for cx in 1.0 0.75 0.6 0.5 0.4; do
  python ../lowhold_entry/run_rx.py $EXE $P q1 3z_climbx$cx --levels 90 --rates 60,150 --reps 3 --workers 3 --env KILN_LT_CLIMB_X=$cx --env KILN_LT_MAXC=250
done
for hx in 2.0 3.0; do
  python ../lowhold_entry/run_rx.py $EXE $P q1 3z_holdx$hx --levels 90 --rates 60,150 --reps 3 --workers 3 --env KILN_LT_HOLD_X=$hx --env KILN_LT_MAXC=250
done
