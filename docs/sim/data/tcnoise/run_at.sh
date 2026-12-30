#!/bin/bash
# usage: run_at.sh <exe dir> <outroot>  autotune rows with other step sizes (A = off step C, B = A * 0.227) and the residual of the candidate filter (A 1.7); 4 jobs at a time
EXE=$1; ROOT=$2; mkdir -p "$ROOT"
cd "$(dirname "$0")/../ownerkiln"
jobs="nom:3:2:1.7 nom:3:2:25 nom:3:2:40 nom:1:0:1.7 nom:1:0:25 nom:1:0:40 low:3:2:1.7 low:3:2:25"
printf '%s\n' $jobs | xargs -P 4 -I{} bash -c '
 IFS=: read br zc nzone amp <<< "$1"
 tag="${br}_z${zc}_A${amp}"
 b=$(python -c "print(round($amp*0.227,2))")
 export KILN_TCNOISE="$nzone,$amp,$b,15,940"
 if [ "$zc" = 3 ]; then extra="--rows at"; else extra="--tc top --rows at"; fi
 python ownerkiln_rows.py "$2" --out "$3/$tag" --bracket $br --ct on --zones $zc $extra > "$3/$tag.out" 2>&1
' _ {} "$EXE" "$ROOT"
echo done
