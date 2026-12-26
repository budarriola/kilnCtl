#!/bin/bash
# usage: run_at_seeds.sh <exe dir> <outroot>  nominal three-zone autotune, noise on the top zone (sim zone 2), amplitude A (B = 0.227 A) x seeds; 4 jobs at a time
EXE=$1; ROOT=$2; mkdir -p "$ROOT"
cd "$(dirname "$0")/../ownerkiln"
jobs="0.5:5 0.5:9 1.7:5 1.7:9 11:5 11:9 11:13"
printf '%s\n' $jobs | xargs -P 4 -I{} bash -c '
 IFS=: read amp seed <<< "$1"
 tag="nom_z3_A${amp}_s${seed}"
 b=$(python -c "print(round($amp*0.227,3))")
 export KILN_TCNOISE="2,$amp,$b,15,940,$seed"
 python ownerkiln_rows.py "$2" --out "$3/$tag" --bracket nom --ct on --zones 3 --rows at > "$3/$tag.out" 2>&1
' _ {} "$EXE" "$ROOT"
echo done
