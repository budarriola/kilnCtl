#!/bin/bash
# usage: run1.sh EXE LABEL [ENV=val ...] -> label,end,end_s,hours,cone_b,cone_m,cone_t,peakS_b,peakS_m,peakS_t,fault_t,fault_guard,fs_zone,release_reasons
EXE=$1; L=$2; shift 2
O=$RAWD/$(echo "$L" | tr '/ |' '___').txt
env RX_PHASE=1 RX_QUIET=0 "$@" "$EXE" > "$O" 2>&1
row=$(grep -a '^ROW' "$O"|head -1); res=$(grep -a '^RESULT' "$O"|head -1)
fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
case $fin in 10) end=done;; 01) end=fault;; 00) end=capped;; *) end=refused;; esac
fz=$(grep -a '^FINSHORT' "$O" | sed -n 's/.*zone \([0-9]\) at.*/\1/p'); [ -n "$fz" ] && end=finshort
es=$(echo "$row" | sed -n 's/.*end of run \([0-9]*\) s.*/\1/p')
h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
pk=($(echo "$res" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
ft=$(grep -a "RUN-FAULT" "$O" | head -1 | sed -n 's/^TRIP [^ ]* t=\([0-9]*\) s .* zone \([0-9]\) guard \([0-9]*\) .*/\1,g\3/p'); [ -z "$ft" ] && ft=","
rr=$(grep -a '^WZRCOMMIT' "$O" | sed -n 's/.*seg \([0-9]*\) dwelling \([01]\) reason \([0-9]*\).*/\3/p' | tr '\n' '+' | sed 's/+$//')
echo "$L,$end,$es,$h,${c[0]},${c[1]},${c[2]},${pk[0]},${pk[1]},${pk[2]},$ft,$fz,$rr"
