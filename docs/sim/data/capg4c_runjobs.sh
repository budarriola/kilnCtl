#!/bin/bash
# usage: runjobs.sh EXE jobs.txt out.csv [extra env...]
EXE=$1; J=$2; OUT=$3; shift 3
export EXE; export EXTRA="$*"; export RAWD=/c/wt/capg4c_out/raw_${OUT%.csv}
echo "label,end,hours,cone_bot,cone_mid,cone_top,fault_t,fault_guard,g4peak,unrelieved,release_reasons" > $OUT
cat $J | xargs -P 20 -I{} bash -c 'l="${1%%|*}"; e="${1#*|}"; /c/wt/capg4c_out/run1.sh "$EXE" "$l" $e $EXTRA' _ {} | sort >> $OUT
