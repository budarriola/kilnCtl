#!/bin/bash
EXE=$1; L=$2; shift 2
O=$RAWD/$(echo "$L" | tr '/ |' '___').txt
env RX_PHASE=1 RX_QUIET=0 "$@" "$EXE" > "$O" 2>&1
row=$(grep -a '^ROW' "$O"|head -1); res=$(grep -a '^RESULT' "$O"|head -1)
fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
case $fin in 10) end=done;; 01) end=fault;; 00) end=capped;; *) end=refused;; esac
fz=$(grep -a '^FINSHORT' "$O" | sed -n 's/.*zone \([0-9]\) at.*/\1/p'); [ -n "$fz" ] && end=finshort
es=$(echo "$row" | sed -n 's/.*end of run \([0-9]*\) s.*/\1/p')
inj=$(grep -a "^FAULT injected" "$O" | sed -n 's/^FAULT injected at \([0-9]*\) s.*/\1/p')
rf=$(grep -a "RUN-FAULT" "$O" | head -1)
tt=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/\1/p'); g=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/g\2/p')
if [ -z "$tt" ]; then pc=$(grep -a "^TRIP.* guard 1[0-9][0-9] " "$O" | head -1); tt=$(echo "$pc" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*/\1/p'); g=$(echo "$pc" | sed -n 's/.*guard \(1[0-9][0-9]\).*/P\1/p'); fi
pk=($(echo "$res" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
rel=$(grep -a -c '^WZRCOMMIT' "$O")
fe=$(grep -a "^G4FOLLOW_ENTER" "$O" | head -1 | sed -n "s/^G4FOLLOW_ENTER at \([0-9]*\) s zone \([0-9]\).*/\1:z\2/p"); nent=$(grep -a -c "^G4FOLLOW_ENTER" "$O"); echo "$L,$end,$es,$inj,$tt,$g,${pk[0]},${pk[1]},${pk[2]},${c[0]},${c[1]},${c[2]},$h,$fz,$rel,$fe,$nent"
