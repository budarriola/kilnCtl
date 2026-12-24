#!/bin/bash
# usage: runall.sh TAG [env...]  : fault rows (420), pert, alt21, matrix, stall, bo with the same exe
cd /c/wt/g4fbuild_out/g4
TAG=$1; shift
EXE=/c/wt/g4fbuild_out/ht/kilnctl_host_tests_sim_realexec.exe
./runfaults2.sh $EXE C_$TAG.csv rawC_$TAG "$@" > /dev/null 2>&1
for set in pert alt21; do ./runjobs.sh $EXE jobs_$set.txt H_${set}_$TAG.csv rawH_${set}_$TAG "$@"; done
./matrix.sh $EXE HB_$TAG.csv "$@"
JOBS=jobs_stall.txt ./runfaults3.sh $EXE S_$TAG.csv rawS_$TAG "$@" > /dev/null 2>&1
./runjobs.sh $EXE jobs_bo.txt HBO_$TAG.csv rawHBO_$TAG "$@"
touch done_$TAG
