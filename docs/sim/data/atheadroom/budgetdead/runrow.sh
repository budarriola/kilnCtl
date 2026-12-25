#!/bin/bash
# usage: runrow.sh exedir bracket ct(on|off) level(cone6|default) out
exe=$1/kilnctl_host_tests_sim_tube_study.exe
export KILN_OWNERKILN_BRACKET=$2 KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=3 KILN_TUBE_REAL_STOP=1 KILN_G1AT_ATONLY=1 KILN_TUBE_KILNMAX=1355
[ "$4" = cone6 ] && export KILN_TUBE_TTEST=1222.2
[ "$3" = on ] && export KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1
$exe > $5 2>&1
echo EXIT $? >> $5
