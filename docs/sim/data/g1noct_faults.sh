#!/bin/bash
# G1SLOW study: fault detection rows on the real-executor harness. Usage: g1noct_faults.sh <sim_realexec.exe> <out.csv>
# One plant per variant (22000 CT total), profile 15 (h10 cone 6, plan peak 1212.8 C), fault on zone 2 injected when its true sensor node reaches AT_C
# (k4 = all three elements dead; relay open has the same plant and CT signature as a dead element and is not a separate row; weak = RX_FAULT_FRAC 0.5).
EXE="$1"; OUT="$2"; shift 2
D="$(cd "$(dirname "$0")" && pwd)/g1slow_plants"
echo "plant,fault,at_c,inject_s,end,first_runfault_s,delay_s,guard,peak_bot,peak_mid,peak_top,detail" > "$OUT"
for v in 0 2; do for f in dead k4 frozen detached weld weak tcstep; do for at in 600 1000; do
  t=$(env RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_22000.txt" RX_PROF=15 RX_QUIET=1 RX_FAULT=$f RX_FAULT_ZONE=2 RX_FAULT_AT=$at RX_MAX_H=30 "$@" "$EXE" 2>&1)
  inj=$(echo "$t" | grep -a "^FAULT injected" | sed -n 's/^FAULT injected at \([0-9]*\) s.*/\1/p')
  row=$(echo "$t" | grep -a "^ROW" | head -1)
  fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  rf=$(echo "$t" | grep -a "RUN-FAULT" | head -1)
  ft=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/\1;\3;\4/p')
  pico=$(echo "$t" | grep -a "^TRIP.* guard 1[0-9][0-9] " | head -1 | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \(1[0-9][0-9]\).*/\1;P\2;pico/p')
  [ -z "$ft" ] && ft="$pico"
  tt=${ft%%;*}; g=$(echo "$ft" | cut -d';' -f2); d=$(echo "$ft" | cut -d';' -f3- | tr ',' ' ' | cut -c1-70)
  pk=($(echo "$t" | grep -a "^RESULT" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
  delay=""; [ -n "$tt" ] && [ -n "$inj" ] && delay=$((tt-inj))
  echo "v$v,$f,$at,$inj,$end,$tt,$delay,$g,${pk[0]},${pk[1]},${pk[2]},$d" >> "$OUT"
done; done; done
