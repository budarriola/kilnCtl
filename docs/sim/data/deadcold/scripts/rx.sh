#!/bin/bash
# usage: rx.sh TAG GAINS PROF [VAR=val ...]
S=/c/wt/deadcold_scratch; tag=$1; g=$2; prof=$3; shift 3
export KILN_OWNERKILN_BRACKET=${BRACKET:-nom} RX_VARIANT=4 RX_MAX_H=${MAXH:-60} RX_KILN_MAX=1355 RX_FILE=$S/g/$g RX_PROF=$prof RX_TRACE=$S/tr/$tag.csv RX_TRACE2=$S/tr/$tag.t2.csv RX_PHASE=1 RX_XZONE_C=150 RX_XZONE_PERIOD_S=1800
for kv in "$@"; do export "$kv"; done
${EXE:-$S/bx/kilnctl_host_tests_sim_realexec.exe} > $S/out/$tag.txt 2>&1
