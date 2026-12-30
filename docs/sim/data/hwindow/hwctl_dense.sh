#!/bin/bash
# HWINDOW-CTL dense window scan (10 windows between 65 and 150 s, 72 rows each): hwctl_dense.sh <sim_realexec.exe> <outdir>
cd "$(dirname "$0")"; EXE=$1; O=$2
W=65000,70000,75000,80000,100000,105000,110000,130000,140000,150000
python hwg3_run.py $EXE $O/dn_dev.csv --plants nom,x3,oz --windows $W --jobs 22 --tag dev
python hwg3_run.py $EXE $O/dn_c1.csv --plants nom,x3,oz --windows $W --jobs 22 --tag c1 --env HW_CAND=1
python hwg3_run.py $EXE $O/dn_c2.csv --plants nom,x3,oz --windows $W --jobs 22 --tag c2 --env HW_CAND=2
python hwg3_run.py $EXE $O/dn_c4.csv --plants nom,x3,oz --windows $W --jobs 22 --tag c4 --env RX_KP_X=0.5 RX_KI_X=0.5
python hwg3_run.py $EXE $O/dn_c4c2.csv --plants nom,x3,oz --windows $W --jobs 22 --tag c4c2 --env RX_KP_X=0.5 RX_KI_X=0.5 HW_CAND=2
