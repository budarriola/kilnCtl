#!/bin/bash
# usage: mx.sh exe out.csv [env assigns...]   (parallel over 48 rows; trace/phase output in out.d/)
EXE="$1"; OUT="$2"; shift 2
D=/c/wt/c10weak_7ekwqh/docs/sim/data/g1slow_plants
W="${OUT%.csv}.d"; mkdir -p "$W"
export EXE D W
export EXTRA="$*"
one() {
  v=$1; ct=$2; p=$3
  env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_${ct}.txt" RX_PROF=$p RX_QUIET=1 $EXTRA "$EXE" > "$W/${v}_${ct}_${p}.txt" 2>&1
}
export -f one
for v in 0 1 2; do for ct in 22000 33000; do for p in 11 12 13 18 19 20 21 22; do echo "$v $ct $p"; done; done; done | xargs -P 10 -L1 bash -c 'one $0 $1 $2'
declare -A NAME=([11]=C10COOL60 [12]=C10COOL150 [13]=C10RPL [18]=C6DHSC [19]=C5DHSC [20]=QICA [21]=C6IRED [22]=FSCG1)
echo "plant,profile,end,hours,cone_bot,cone_mid,cone_top,tail_bot,tail_mid,tail_top,trips,first_trip" > "$OUT"
for v in 0 1 2; do for ct in 22000 33000; do for p in 11 12 13 18 19 20 21 22; do
  t=$(cat "$W/${v}_${ct}_${p}.txt")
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
