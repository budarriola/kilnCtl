#!/bin/bash
# usage: runfaults2.sh EXE out.csv RAWDIR [ENV=val ...]
EXE=$1; OUT=$2; export RAWD=$3; shift 3; mkdir -p $RAWD; export EXE; export XE="$*"
echo "sched,zone,fault,param,at,end,end_s,inject_s,fault_t,guard,peak_bot,peak_mid,peak_top,cone_b,cone_m,cone_t,hours,fs_zone,releases,follow,nfollow" > $OUT
cat /c/wt/g4follow_out/${JOBS:-jobs_faults.txt} | xargs -P 20 -d '\n' -I{} bash -c 'l="${1%|*}"; e="${1##*|}"; /c/wt/g4follow_out/fr2.sh "$EXE" "$l" $e $XE' _ {} | sort >> $OUT
