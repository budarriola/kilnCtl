#!/bin/bash
# usage: run_ok_matrix.sh <exe dir> <outroot> <tag> <mode> [extra env as VAR=val ...]; 4 jobs at a time (brackets x ct)
EXE=$1; ROOT=$2; TAG=$3; MODE=$4; shift 4
for kv in "$@"; do export "$kv"; done
export KILN_ATSET_DBG=1
cd "$(dirname "$0")"
jobs_list=""
for br in nom low high asrun; do for ct in on off; do jobs_list="$jobs_list $br:$ct"; done; done
printf '%s\n' $jobs_list | xargs -P 4 -I{} bash -c 'br=${1%%:*}; ct=${1##*:}; python atsettle_rows.py "$2" "$3/$4_${br}_${ct}" "$5" $br $ct > "$3/$4_${br}_${ct}.out" 2>&1' _ {} "$EXE" "$ROOT" "$TAG" "$MODE"
echo done $TAG
