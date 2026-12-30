#!/bin/bash
# usage: run_level_rows.sh <exe dir> <outroot>   2026-12-26 correction: the two-level RAW offset model (KILN_TCNOISE_LEVEL="zone,H0,H1,decay_s,T0,seed", sim_plant.c), 3 jobs at a time.
# job = name:zones:rows:H0:H1:seed ; three-zone jobs disturb sim zone 2 (the top), one-zone jobs sim zone 0. H0 > H1 falls linearly over 7200 s from the onset (T0 940 C).
EXE=$1; ROOT=$2; mkdir -p "$ROOT"
cd "$(dirname "$0")/../ownerkiln"
jobs="off3:3:at,fire:0:0:1 L3s1:3:at,fire:8:1.5:1 L3s2:3:at:8:1.5:2 L3s3:3:at:8:1.5:3 L3s4:3:at:8:1.5:4 L3s5:3:at:8:1.5:5 L3s6:3:at:8:1.5:6
C3_5:3:at:5:5:1 C3_8:3:at,fire:8:8:1 C3_15:3:at,fire:15:15:1 C3_25:3:at:25:25:1 C3_8s2:3:at:8:8:2 C3_15s2:3:at:15:15:2
off1:1:at,fire6:0:0:1 L1s1:1:at,fire6:8:1.5:1 L1s2:1:at:8:1.5:2 L1s3:1:at:8:1.5:3 C1_8:1:at,fire6:8:8:1 C1_15:1:at,fire6:15:15:1 C1_25:1:at:25:25:1"
printf '%s\n' $jobs | xargs -P 3 -I{} bash -c '
 IFS=: read name zc rows h0 h1 seed <<< "$1"
 if [ "$h0" = 0 ]; then unset KILN_TCNOISE_LEVEL; else
   if [ "$zc" = 3 ]; then z=2; else z=0; fi
   export KILN_TCNOISE_LEVEL="$z,$h0,$h1,7200,940,$seed"
 fi
 if [ "$zc" = 3 ]; then extra="--rows $rows"; else extra="--tc top --rows $rows"; fi
 python ownerkiln_rows.py "$2" --out "$3/$name" --bracket nom --ct on --zones $zc $extra > "$3/$name.out" 2>&1
' _ {} "$EXE" "$ROOT"
echo done
