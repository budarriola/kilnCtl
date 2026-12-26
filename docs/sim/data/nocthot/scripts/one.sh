#!/bin/bash
# usage: one.sh TAG BRACKET PROF GAINS [VAR=val ...]   (exe from $EXE)
S=/c/wt/nocthot_scratch; tag=$1; br=$2; prof=$3; g=$4; shift 4
export KILN_OWNERKILN_BRACKET=$br RX_VARIANT=4 RX_MAX_H=${MAXH:-60} RX_KILN_MAX=1355 RX_FILE=$S/g/$g RX_PROF=$prof RX_TRACE=$S/tr/$tag.csv RX_PHASE=1 RX_XZONE_C=150 RX_XZONE_PERIOD_S=1800 DC_EVENTS=1 DC_K4CLOSED=1 RX_SEED=0
for kv in "$@"; do export "$kv"; done
${EXE:-$S/bx2/kilnctl_host_tests_sim_realexec.exe} > $S/out/$tag.txt 2> $S/out/$tag.err
