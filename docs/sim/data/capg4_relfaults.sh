#!/bin/bash
# usage: relfaults.sh EXE OUT.csv [extra env] -- faults injected AFTER the weak-zone release on the brtf6slow row (release at 17199 s, top at about 1005 C then)
EXE="$1"; OUT="$2"; shift 2; export EXE EXTRA="$*"; W="${OUT%.csv}.d"; mkdir -p "$W"; export W
one() { z=$1; f=$2; at=$3; env RX_ROW=brtf6slow RX_MAX_RAMP=400 RX_QUIET=1 RX_FAULT=$f RX_FAULT_ZONE=$z RX_FAULT_AT=$at RX_MAX_H=30 $EXTRA "$EXE" > "$W/z${z}_${f}_$at.txt" 2>&1; }
export -f one
for z in 0 2; do for f in dead k4 frozen detached weld weak slide nstuck pulled; do for at in 1050 1100; do echo "$z $f $at"; done; done; done | xargs -P 22 -L1 bash -c 'one $0 $1 $2'
echo "zone,fault,at_c,inject_s,end,first_runfault_s,delay_s,guard,peak_bot,peak_mid,peak_top,hours,detail" > "$OUT"
for z in 0 2; do for f in dead k4 frozen detached weld weak slide nstuck pulled; do for at in 1050 1100; do
  t=$(cat "$W/z${z}_${f}_$at.txt")
  inj=$(echo "$t" | grep -a "^FAULT injected" | sed -n 's/^FAULT injected at \([0-9]*\) s.*/\1/p')
  row=$(echo "$t" | grep -a "^ROW" | head -1); fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  rf=$(echo "$t" | grep -a "RUN-FAULT" | head -1)
  ft=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/\1;\3;\4/p')
  pico=$(echo "$t" | grep -a "^TRIP.* guard 1[0-9][0-9] " | head -1 | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \(1[0-9][0-9]\).*/\1;P\2;pico/p')
  [ -z "$ft" ] && ft="$pico"
  tt=${ft%%;*}; g=$(echo "$ft" | cut -d';' -f2); d=$(echo "$ft" | cut -d';' -f3- | tr ',' ' ' | cut -c1-50)
  pk=($(echo "$t" | grep -a "^RESULT" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
  h=$(echo "$t" | grep -a "^RESULT" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
  delay=""; [ -n "$tt" ] && [ -n "$inj" ] && delay=$((tt-inj))
  echo "z$z,$f,$at,$inj,$end,$tt,$delay,$g,${pk[0]},${pk[1]},${pk[2]},$h,$d" >> "$OUT"
done; done; done
