#!/bin/bash
# usage: runfaults.sh EXE out.csv [extra env]
EXE=$1; OUT=$2; shift 2; export EXE; export EXTRA="$*"; export RAWD=/c/wt/capg4c_out/rawf_${OUT%.csv}
echo "sched,zone,fault,param,at,end,inject_s,detect_s,delay_s,guard,peak_bot,peak_mid,peak_top,cone_b,cone_m,cone_t,hours,releases" > $OUT
cat /c/wt/capg4c_out/jobs_faults2.txt | xargs -P 20 -d '\n' -I{} bash -c 'l="${1%|*}"; e="${1##*|}"; /c/wt/capg4c_out/fr1.sh "$EXE" "$l" $e $EXTRA' _ {} | sort >> $OUT
