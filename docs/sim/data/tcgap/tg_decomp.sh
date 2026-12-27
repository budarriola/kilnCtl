#!/bin/bash
# TCGAP decomposition: ownerkiln3, cone 6, a dropout of D s on the middle zone at true 1100 C, prototype modes one at a time (TG_MODE bits: 1 A hold own duty, 2 B keep PID state, 4 D freeze back-off, 8 E keep guard windows, 16 F one-zone hold)
# usage: tg_decomp.sh <exe> <gains dir>
X=$1; G=$2
for d in 30 60 120 300; do for m in 0 1 2 4 5 8 10 3; do
  r=$(env RX_QUIET=1 RX_PROF=15 KILN_OWNERKILN_BRACKET=nom RX_KILN_MAX=1355 RX_MAX_H=60 RX_VARIANT=5 RX_FILE=$G/L.txt RX_FAULT=open RX_FAULT_DUR=$d RX_FAULT_ZONE=1 RX_FAULT_AT=1100 TG_MODE=$m TG_N=300 $X | grep -a -E "^(RESULT|FINSHORT|TRIP)" | tr '\n' ' ' | cut -c1-170)
  echo "dur $d mode $m: $r"
done; done
