#!/bin/bash
# candidate screen on the 3-zone ownerkiln nom plant, 90 and 120 C holds at 60 and 150 C/h (3 reps)
cd "$(dirname "$0")"
EXE=${EXE:-C:/wt/lowtempff_scratch/build/kilnctl_host_tests_sim_realexec.exe}
export LHE_SCRATCH=${LHE_SCRATCH:-/c/wt/lowtempff_scratch}
export KILN_OWNERKILN_BRACKET=nom RX_VARIANT=3 RX_KILN_MAX=1355 KILN_TUBE_KILNMAX=1355
P=../ownerkiln/rows_r6/rxfile_fire_nom_cton.txt
run() { n=$1; shift; echo "== $n"; python ../lowhold_entry/run_rx.py $EXE $P cand ${n} --levels 90,120 --rates 60,150 --reps 3 --workers 3 "$@"; }
run A045 --env KILN_LT_A_SMIN=0.45
run A030 --env KILN_LT_A_SMIN=0.30
run C5e5 --env KILN_LT_C_GAIN=5e-5
run C2e4 --env KILN_LT_C_GAIN=2e-4
