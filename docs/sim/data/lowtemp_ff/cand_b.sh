#!/bin/bash
cd "$(dirname "$0")"
EXE=${EXE:-C:/wt/lowtempff_scratch/build/kilnctl_host_tests_sim_realexec.exe}
export LHE_SCRATCH=${LHE_SCRATCH:-/c/wt/lowtempff_scratch}
export KILN_OWNERKILN_BRACKET=nom RX_VARIANT=3 RX_KILN_MAX=1355 KILN_TUBE_KILNMAX=1355
P=../ownerkiln/rows_r6/rxfile_fire_nom_cton.txt
run() { n=$1; shift; echo "== $n"; python ../lowhold_entry/run_rx.py $EXE $P cand ${n} --levels 90,120 --rates 60,150 --reps 3 --workers 3 "$@"; }
run B1m1 --env KILN_LT_B_MARGIN=1 --env KILN_LT_B_MULT=1 --env KILN_LT_MAXC=250
run B2m15 --env KILN_LT_B_MARGIN=2 --env KILN_LT_B_MULT=1.5 --env KILN_LT_MAXC=250
