#!/bin/bash
# usage: run_rows.sh <exe dir> <outroot>   4 jobs at a time; noise off/on x brackets; 3-zone (disturbed zone = sim zone 2 = the top) and the one-zone plant (zone 0)
EXE=$1; ROOT=$2; mkdir -p "$ROOT"
cd "$(dirname "$0")/../ownerkiln"
jobs="nom:3:0 nom:3:1 low:3:0 low:3:1 asrun:3:0 asrun:3:1 nom:1:0 nom:1:1"
printf '%s\n' $jobs | xargs -P 4 -I{} bash -c '
 IFS=: read br zc nz <<< "$1"
 tag="${br}_z${zc}_n${nz}"
 if [ "$nz" = 1 ]; then if [ "$zc" = 3 ]; then export KILN_TCNOISE="2,11,2.5,15,940"; else export KILN_TCNOISE="0,11,2.5,15,940"; fi; fi
 if [ "$zc" = 3 ]; then extra="--rows at,fire"; else extra="--tc top --rows at,fire6,fire04"; fi
 python ownerkiln_rows.py "$2" --out "$3/$tag" --bracket $br --ct on --zones $zc $extra > "$3/$tag.out" 2>&1
' _ {} "$EXE" "$ROOT"
echo done
