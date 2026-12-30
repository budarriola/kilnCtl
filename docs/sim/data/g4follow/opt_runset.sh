#!/bin/bash
# One set, one mode: bash opt_runset.sh EXE opt_jobs_dead.txt A1 opt_A1_dead.csv rawdir 6   (WT = worktree with the harness plant files; at most 6 processes).
# The job lists of the fault, stall and healthy sets are jobs_faults.txt, jobs_stall.txt, jobs_pert.txt, jobs_alt21.txt of the 2026-12-23 study; the others are the opt_jobs_*.txt files.
# Modes per set: faults, dead, stall, weakp15, weakstart: A B A1 B1 C A3 X; pert, alt21, matrix: A B C. Then: python opt_analyze.py <dir holding opt_<mode>_<set>.csv>.
# usage: opt_runset.sh EXE JOBS MODE OUT.csv RAWDIR [P]   JOBS lines: "label fields joined by |" with the env after the LAST '|' (fault sets: 6 fields, others: 2)
EXE=$1; JOBS=$2; MODE=$3; OUT=$4; RAW=$5; P=${6:-6}
HERE=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$RAW"
export EXE RAW MODE HERE
echo "label,end,end_s,inject_s,fault_t,guard,peak_bot,peak_mid,peak_top,cone_bot,cone_mid,cone_top,hours,fs_zone,releases,enter_zones,n_enter" > "$OUT"
tr -d '\r' < "$JOBS" | grep -v '^$' | while IFS= read -r line; do
  env="${line##*|}"; label="${line%|*}"
  printf '%s\0%s\0' "$label" "$env"
done | xargs -0 -n 2 -P "$P" bash -c '"$HERE/opt_job.sh" "$EXE" "$RAW" "$MODE" "$0" "$1"' >> "$OUT.tmp"
sort "$OUT.tmp" >> "$OUT"; rm -f "$OUT.tmp"
