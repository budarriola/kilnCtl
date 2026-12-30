#!/bin/bash
# candidate C screen (ramp-error learning), worst-case plants, 90 C hold, 100 and 150 C/h, 2 reps. usage: cand_c.sh <gain> <band> <maxc>
cd "$(dirname "$0")"
EXE=${EXE:-C:/wt/lowtempff_scratch/build/kilnctl_host_tests_sim_realexec.exe}
export LHE_SCRATCH=${LHE_SCRATCH:-/c/wt/lowtempff_scratch}
D=../; E3="--env KILN_OWNERKILN_BRACKET=nom --env RX_VARIANT=3 --env RX_KILN_MAX=1355 --env KILN_TUBE_KILNMAX=1355"
CE="--env KILN_LT_C_GAIN=$1 --env KILN_LT_C_BAND=$2 --env KILN_LT_MAXC=$3"
for pl in "3z_nom ${D}ownerkiln/rows_r6/rxfile_fire_nom_cton.txt $E3" "stock ${D}g1slow_plants/R_0_22000.txt" "big_slow ${D}g1slow_plants/R_2_33000.txt" "small_fast ${D}g1slow_plants/R_1_22000.txt"; do
  set -- $pl; n=$1; p=$2; shift 2
  echo "== $n C gain=$CE"; python ../lowhold_entry/run_rx.py $EXE $p c_scr c_$n --levels 90 --rates 60,100,150 --reps 2 --workers 3 "$@" $CE | grep -v "^level"
done
