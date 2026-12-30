#!/bin/bash
# G1PEER: pulled, slide and nstuck rows on the MIDDLE zone (zone 1) of a spread kiln: pass RX_WEAK_FRAC=0.6 RX_WEAK_ZONE=2 (weak Top) as extra env. Same rows as g1noct_faults2.sh.
# Usage: g1slow_faults2.sh <sim_realexec.exe> <out.csv> <gates>   (gates = G1SLOW_GATES study mask: 8 dev today, 0 g1ct as built, 1 G-T, 2 G-F, 4 G-P, 7 all, 18 = 16+2 slope)
# Plant v0 nominal, v2 slow (22000 CT total); zone 2 = Top, zone 0 = Bottom. Profiles: 24 = h30 cone 6, 25 = h15 cone 10, 7 = C6PLST (55 C/h candle), 14 = h10 cone 04 (60 C/h).
EXE="$1"; OUT="$2"; GATES="$3"; shift 3; EXTRA="$*"
D="$(cd "$(dirname "$0")" && pwd)/g1slow_plants"
echo "plant,zone,profile,fault,param,gates,end,t_end_s,guard,true_over_plan_c,cone_vs_plan_total,peak_true_fz,cone_final_fz,detail" > "$OUT"
run() { # v zone prof fault param envs...
  local v=$1 z=$2 p=$3 f=$4 par=$5; shift 5
  t=$(env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_22000.txt" RX_PROF=$p RX_QUIET=1 RX_FAULT=$f RX_FAULT_ZONE=$z RX_MAX_H=40 G1SLOW_GATES=$GATES $EXTRA "$@" "$EXE" 2>&1)
  row=$(echo "$t" | grep -a "^ROW" | head -1)
  fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  fe=$(echo "$t" | grep -a "^FAULTEND" | head -1)
  tt=$(echo "$fe" | sed -n 's/^FAULTEND t=\([0-9]*\) s .*/\1/p')
  g=$(echo "$fe" | sed -n 's/^FAULTEND t=[0-9]* s guard \([0-9]*\) .*/\1/p')
  ov=$(echo "$fe" | sed -n 's/.*over \([-+0-9.]*\) C.*/\1/p')
  co=$(echo "$fe" | sed -n 's/.*cone-vs-plan-total \([-+0-9.]*\).*/\1/p')
  res=$(echo "$t" | grep -a "^RESULT" | head -1)
  idx=$((z+1))
  pk=$(echo "$res" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p' | cut -d' ' -f$idx)
  cf=$(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p' | cut -d' ' -f$idx)
  [ -z "$tt" ] && tt=$(echo "$row" | sed -n 's/.*end of run \([0-9]*\) s.*/\1/p')
  d=$(echo "$t" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP .*: \(.*\)$/\1/p' | tr ',' ';' | cut -c1-70)
  echo "v$v,$z,$p,$f,$par,$GATES,$end,$tt,$g,$ov,$co,$pk,$cf,$d" >> "$OUT"
}
for v in 0 2; do for z in 1; do
  for p in 24 25; do run $v $z $p nstuck hold RX_FAULT_HOLD=1; done
  for p in 24 25; do for r in 0.3 1.0; do
    run $v $z $p slide ramp1000_${r} RX_FAULT_AT=1000 RX_SLIDE_CPM=$r
    run $v $z $p slide hold_${r} RX_FAULT_HOLD=1 RX_SLIDE_CPM=$r
  done; done
  for p in 7 14; do run $v $z $p pulled t0 RX_FAULT_AT=0; done
done; done
