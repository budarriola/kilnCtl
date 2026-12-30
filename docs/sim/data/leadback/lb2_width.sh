#!/bin/bash
# usage: leadb2_run.sh <exe> <name> <cones...> -- env...
E=$1; N=$2; shift 2; CS=(); while [ "$1" != "--" ]; do CS+=($1); shift; done; shift
args=""; for kv in "$@"; do args="$args --env $kv"; done
cd /c/wt/leadb2_v7ftx0/docs/sim/data/leadback
for c in "${CS[@]}"; do python lb_run.py $E C:/wt/leadb2_g3/g /c/wt/leadb2_rows/width_${N}_c$c.csv --set width --cones $c $args --workers 3 >/dev/null; done
