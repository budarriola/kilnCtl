#!/bin/bash
# G1SLOW study: 6 plants x 8 profiles on the real-executor harness. Usage: g1slow_matrix.sh <sim_realexec.exe> <out.csv> [extra env assignments...]
# Plant files: docs/sim/data/g1slow_plants (RXPLANT/RXZ/RXPROF lines; profiles 18..22 = built-ins C6DHSC C5DHSC QICA C6IRED FSCG1 appended by KILN_REH_BUILTIN).
EXE="$1"; OUT="$2"; shift 2
D="$(cd "$(dirname "$0")" && pwd)/g1slow_plants"
declare -A NAME=([11]=C10COOL60 [12]=C10COOL150 [13]=C10RPL [18]=C6DHSC [19]=C5DHSC [20]=QICA [21]=C6IRED [22]=FSCG1)
echo "plant,profile,end,hours,cone_bot,cone_mid,cone_top,tail_bot,tail_mid,tail_top,trips,first_trip" > "$OUT"
for v in 0 1 2; do for ct in 22000 33000; do for p in 11 12 13 18 19 20 21 22; do
  t=$(env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_${ct}.txt" RX_PROF=$p RX_QUIET=1 "$@" "$EXE" 2>&1)
  res=$(echo "$t" | grep -a "^RESULT" | head -1)
  row=$(echo "$t" | grep -a "^ROW" | head -1)
  tail=$(echo "$t" | grep -a "^CONE_TAIL" | head -1)
  fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
  c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
  tl=($(echo "$tail" | sed -n 's/^CONE_TAIL bot\/mid\/top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
  tr=$(echo "$res" | sed -n 's/.* trips \([0-9]*\).*/\1/p')
  ft=$(echo "$t" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP [^ ]* t=\([0-9]*\) s .* zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/t=\1 z\2 g\3 \4/p' | tr ',' ';')
  echo "${NAME[$p]}_v${v}_${ct},${NAME[$p]},$end,$h,${c[0]},${c[1]},${c[2]},${tl[0]},${tl[1]},${tl[2]},$tr,$ft" >> "$OUT"
done; done; done
