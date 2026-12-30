#!/bin/bash
# usage: runrow_weak.sh exedir zone,delay_s,power_left_pct out   (nom bracket, cone 6, kiln maximum 1355 C, sensors on; run from firmware/KilnFW/App/test)
exe=$1/kilnctl_host_tests_sim_tube_study.exe
export KILN_OWNERKILN_BRACKET=nom KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=3 KILN_TUBE_REAL_STOP=1 KILN_G1AT_ATONLY=1 KILN_TUBE_KILNMAX=1355 KILN_TUBE_TTEST=1222.2 KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1
export KILN_TUBE_BDKILL=$2
$exe > $3 2>&1
echo EXIT $? >> $3
