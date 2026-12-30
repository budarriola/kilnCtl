#!/bin/bash
# usage: runat.sh <bracket> <tag> [extra env k=v ...]
br=$1; tag=$2; shift 2
export KILN_OWNERKILN_BRACKET=$br KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=3 KILN_TUBE_REAL_STOP=1 KILN_TUBE_TTEST=1222.2 KILN_G1AT_ATONLY=1 KILN_TUBE_CT=1 KILN_TUBE_TL=1
for kv in "$@"; do case $kv in -*) unset ${kv#-};; *) export "$kv";; esac; done
${EXE:-/c/wt/atc6_scratch/build/kilnctl_host_tests_sim_tube_study.exe} > /c/wt/atc6_scratch/out/$tag.full 2>&1
echo done > /c/wt/atc6_scratch/out/$tag.done
