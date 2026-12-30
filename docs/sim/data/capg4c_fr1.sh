#!/bin/bash
# usage: fr1.sh EXE LABEL ENV...   -> CSV: label,end,inject_s,detect_s,delay_s,guard,peak_bot,peak_mid,peak_top,cone_b,cone_m,cone_t,hours
EXE=$1; L=$2; shift 2
RAWD=${RAWD:-/c/wt/capg4c_out/rawf}; mkdir -p $RAWD
O=$RAWD/$(echo "$L" | tr '/ |' '___').txt
env RX_PHASE=1 RX_QUIET=0 "$@" "$EXE" > "$O" 2>&1
row=$(grep -a '^ROW' "$O"|head -1); res=$(grep -a '^RESULT' "$O"|head -1)
fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
case $fin in 10) end=done;; 01) end=fault;; 00) end=capped;; *) end=refused;; esac
inj=$(grep -a "^FAULT injected" "$O" | sed -n 's/^FAULT injected at \([0-9]*\) s.*/\1/p')
rf=$(grep -a "RUN-FAULT" "$O" | head -1)
tt=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/\1/p'); g=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/g\2/p')
if [ -z "$tt" ]; then pc=$(grep -a "^TRIP.* guard 1[0-9][0-9] " "$O" | head -1); tt=$(echo "$pc" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*/\1/p'); g=$(echo "$pc" | sed -n 's/.*guard \(1[0-9][0-9]\).*/P\1/p'); fi
dl=""; [ -n "$tt" ] && [ -n "$inj" ] && dl=$((tt-inj))
pk=($(echo "$res" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
rel=$(grep -a -c '^WZRCOMMIT' "$O")
echo "$L,$end,$inj,$tt,$dl,$g,${pk[0]},${pk[1]},${pk[2]},${c[0]},${c[1]},${c[2]},$h,$rel"
