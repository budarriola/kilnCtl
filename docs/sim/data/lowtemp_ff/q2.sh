#!/bin/bash
# Q2/Q5: overshoot of the 90 and 120 C holds (reading peak over the level in the first 20 min, mean/worst of 2) per plant, base and candidates.
# usage: q2.sh <variant> <rates>   variant = base | A250 | B250
cd "$(dirname "$0")"
EXE=${EXE:-C:/wt/lowtempff_scratch/build/kilnctl_host_tests_sim_realexec.exe}
export LHE_SCRATCH=${LHE_SCRATCH:-/c/wt/lowtempff_scratch}
VAR=$1; RATES=$2; D=../
case $VAR in base) ENV="";; A250) ENV="--env KILN_LT_A_SMIN=0.45 --env KILN_LT_MAXC=250";; B250) ENV="--env KILN_LT_B_MARGIN=1 --env KILN_LT_B_MULT=1 --env KILN_LT_MAXC=250";; esac
E3="--env KILN_OWNERKILN_BRACKET=nom --env RX_VARIANT=3 --env RX_KILN_MAX=1355 --env KILN_TUBE_KILNMAX=1355"
EH="--env KILN_OWNERKILN_BRACKET=high --env RX_VARIANT=3 --env RX_KILN_MAX=1355 --env KILN_TUBE_KILNMAX=1355"
E1="$E3 --env RX_ONEZONE=1 --env KILN_ONEZONE=1 --env KILN_OWNERKILN_ONEZ_TC=mid"
run() { n=$1; p=$2; shift 2; echo "== $n $VAR"; python ../lowhold_entry/run_rx.py $EXE $p q2 ${n}_$VAR --levels 90,120 --rates $RATES --reps 2 --workers 3 "$@" $ENV | grep -v "^level"; }
run 3z_nom ${D}ownerkiln/rows_r6/rxfile_fire_nom_cton.txt $E3
run 3z_high ${D}ownerkiln/rows_r6/rxfile_fire_high_cton.txt $EH
run 1z_nom ${D}ownerkiln/rows_onez/rxfile_fire04_autotune_nom_cton_1z_mid.txt $E1
run stock ${D}g1slow_plants/R_0_22000.txt
run small_fast ${D}g1slow_plants/R_1_22000.txt
run big_slow ${D}g1slow_plants/R_2_33000.txt
