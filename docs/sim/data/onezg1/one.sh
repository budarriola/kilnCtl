#!/bin/bash
# usage: one.sh name start gainfile pwr [extra env k=v ...]  -> t_<name>/ (tr.csv, out.txt)
n=$1; s=$2; g=$3; p=$4; shift 4
mkdir -p /c/wt/onezg1_s/t_$n; cd /c/wt/onezg1_s/t_$n
env RX_QUIET=1 RX_PROF=${PROF:-15} RX_SEED=1 RX_START_C=$s RX_FILE=C:/wt/onezg1_e40x8c/docs/sim/data/intband/g/$g RX_PRESET=size_6h_3z RX_ONEZONE=1 RX_MAX_H=40 RX_PWR_X=$p RX_TRACE=C:/wt/onezg1_s/t_$n/tr.csv "$@" ${EXE:-/c/wt/onezg1_s/base.exe} > out.txt 2>&1
grep -E "^TRIP|^RESULT|^ROW" out.txt | cut -c1-260 | head -4
