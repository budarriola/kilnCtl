#!/bin/bash
# usage: runjobs.sh EXE jobs.txt out.csv RAWDIR
EXE=$1; J=$2; OUT=$3; export RAWD=$4; mkdir -p $RAWD; export EXE
echo "label,end,end_s,hours,cone_bot,cone_mid,cone_top,peak_bot,peak_mid,peak_top,fault_t,fault_guard,fs_zone,release_reasons" > $OUT
cat $J | xargs -P 8 -d '\n' -I{} bash -c 'l="${1%%|*}"; e="${1#*|}"; /c/wt/g4follow_out/run1.sh "$EXE" "$l" $e' _ {} | sort >> $OUT
