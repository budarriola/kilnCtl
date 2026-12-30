#!/bin/bash
# G1SLOW study: the brtf6slow gain grid (kp x Ti, fixed gains, no model, RX_MAX_RAMP=1000). Usage: g1slow_grid.sh <sim_realexec.exe> <out.csv> [extra env assignments...]
EXE="$1"; OUT="$2"; shift 2
echo "kp,ti_s,end,hours,cone_bot,cone_mid,cone_top,detail" > "$OUT"
for kp in 0.02 0.025 0.03; do for ti in 600 900 1200; do
  r=$(env RX_ROW=brtf6slow RX_MAX_RAMP=1000 RX_KP=$kp RX_TI_S=$ti RX_QUIET=1 "$@" "$EXE" 2>&1)
  fin=$(echo "$r" | grep -a "^ROW" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  v=($(echo "$r" | grep -a "^RESULT" | sed -n 's/.*hours \([0-9.]*\) cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) peakS.*/\1 \2 \3 \4/p'))
  d=$(echo "$r" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP .* t=\([0-9]*\) s .*zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/t=\1 z\2 g\3 \4/p' | tr ',' ';' | cut -c1-90)
  echo "$kp,$ti,$end,${v[0]},${v[1]},${v[2]},${v[3]},$d" >> "$OUT"
done; done
