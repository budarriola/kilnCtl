#!/bin/bash
# G1PEER: run every set for one candidate mode. Usage: g1peer_all.sh <sim_realexec.exe (study build with G1PEER switch)> <outdir> <mode 0 dev | 1 between | 2 wider>
EXE="$1"; O="$2"; M="$3"; H="$(cd "$(dirname "$0")" && pwd)"; mkdir -p "$O"
export G1PEER=$M
"$H/g1noct_grid.sh" "$EXE" "$O/grid_$M.csv" G1PEER=$M &
"$H/g1slow_matrix.sh" "$EXE" "$O/matrix_$M.csv" G1PEER=$M &
"$H/g1noct_faults.sh" "$EXE" "$O/faults_$M.csv" G1PEER=$M &
"$H/g1noct_faults2.sh" "$EXE" "$O/faults2_$M.csv" 8 G1PEER=$M &
"$H/g1peer_mid.sh" "$EXE" "$O/mid_$M.csv" 8 RX_WEAK_FRAC=0.6 RX_WEAK_ZONE=2 G1PEER=$M &
wait
