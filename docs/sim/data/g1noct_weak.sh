#!/bin/bash
# G1NOCT study part B: weak-zone rows (RX_WEAK_FRAC on the Top zone from the start; a weak kiln must finish, not fault).
# Usage: g1noct_weak.sh <sim_realexec.exe> <out.csv> [extra env assignments...]
EXE="$1"; OUT="$2"; shift 2
D="$(cd "$(dirname "$0")" && pwd)/g1slow_plants"
echo "plant,profile,frac,end,hours,cone_bot,cone_mid,cone_top,trip" > "$OUT"
for v in 0 2; do for p in 15 24 13; do for fr in 0.5 0.6 0.75; do
  t=$(env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_22000.txt" RX_PROF=$p RX_QUIET=1 RX_WEAK_FRAC=$fr RX_WEAK_ZONE=2 RX_MAX_H=40 "$@" "$EXE" 2>&1)
  fin=$(echo "$t" | grep -a "^ROW" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  v2=($(echo "$t" | grep -a "^RESULT" | sed -n 's/.*hours \([0-9.]*\) cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) peakS.*/\1 \2 \3 \4/p'))
  d=$(echo "$t" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP .* t=\([0-9]*\) s .*zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/t=\1 z\2 g\3/p')
  echo "v$v,$p,$fr,$end,${v2[0]},${v2[1]},${v2[2]},${v2[3]},$d" >> "$OUT"
done; done; done
