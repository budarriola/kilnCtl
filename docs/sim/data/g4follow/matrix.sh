#!/bin/bash
# usage: capg4_matrix.sh exe out.csv [env assigns...]  (48 rows, parallel; raw output in out.d/)
EXE="$1"; OUT="$2"; shift 2
D="/c/wt/g4follow_qezqxv/docs/sim/data/g1slow_plants"
W="${OUT%.csv}.d"; mkdir -p "$W"
export EXE D W
export EXTRA="$*"
one() {
  v=$1; ct=$2; p=$3
  env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_${ct}.txt" RX_PROF=$p RX_QUIET=1 $EXTRA "$EXE" > "$W/${v}_${ct}_${p}.txt" 2>&1
}
export -f one
for v in 0 1 2; do for ct in 22000 33000; do for p in 11 12 13 18 19 20 21 22; do echo "$v $ct $p"; done; done; done | xargs -P 8 -L1 bash -c 'one $0 $1 $2'
declare -A NAME=([11]=C10COOL60 [12]=C10COOL150 [13]=C10RPL [18]=C6DHSC [19]=C5DHSC [20]=QICA [21]=C6IRED [22]=FSCG1 [14]=C10COOL300)
echo "plant,profile,end,hours,cone_bot,cone_mid,cone_top,tail_bot,tail_mid,tail_top,trips,first_trip,flips,fast,held_h,defer_max_s,defer_dropped,lock_h" > "$OUT"
for v in 0 1 2; do for ct in 22000 33000; do for p in 11 12 13 18 19 20 21 22; do
  f="$W/${v}_${ct}_${p}.txt"; [ -f "$f" ] || continue
  t=$(cat "$f")
  res=$(echo "$t" | grep -a "^RESULT" | head -1)
  row=$(echo "$t" | grep -a "^ROW" | head -1)
  tail=$(echo "$t" | grep -a "^CONE_TAIL" | head -1)
  fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  grep -aq '^FINSHORT' "$f" && end=finshort
  h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
  c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
  tl=($(echo "$tail" | sed -n 's/^CONE_TAIL bot\/mid\/top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
  tr=$(echo "$res" | sed -n 's/.* trips \([0-9]*\).*/\1/p')
  ft=$(echo "$t" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP [^ ]* t=\([0-9]*\) s .* zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/t=\1 z\2 g\3 \4/p' | tr ',' ';' | cut -c1-60)
  lsw=$(echo "$t" | grep -a "^LEADSW" | head -1)
  fl=$(echo "$lsw" | awk '{print $4+$5+$6}'); fa=$(echo "$lsw" | awk '{print $9+$10+$11}'); hd=$(echo "$lsw" | awk '{printf "%.2f",($13+$14+$15)/3600}'); lk=$(echo "$lsw" | awk '{print $NF}')
  gd=$(echo "$t" | grep -a "^G1DEFER" | head -1)
  dm=$(echo "$gd" | awk '{m=$4; if($5>m)m=$5; if($6>m)m=$6; print m}'); dd=$(echo "$gd" | awk '{print $10+$11+$12}')
  echo "${NAME[$p]}_v${v}_${ct},${NAME[$p]},$end,$h,${c[0]},${c[1]},${c[2]},${tl[0]},${tl[1]},${tl[2]},$tr,$ft,$fl,$fa,$hd,$dm,$dd,$lk" >> "$OUT"
done; done; done
