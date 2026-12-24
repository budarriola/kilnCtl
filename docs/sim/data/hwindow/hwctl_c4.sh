#!/bin/bash
# HWINDOW-CTL C4 (gain scaling as a window-dead-time proxy): usage hwctl_c4.sh <sim_realexec.exe(b2)> <outdir>
cd "$(dirname "$0")"; EXE=$1; O=$2; W=90000,120000,180000
for kk in "0.7 0.7" "0.5 0.5" "0.5 0.25"; do set -- $kk
  python hwg3_run.py $EXE $O/c4_$1_$2.csv --plants nom,x3,oz --windows $W --jobs 22 --tag c4_$1_$2 --env RX_KP_X=$1 RX_KI_X=$2
done
python hwg3_run.py $EXE $O/c4_dev60.csv --plants nom,x3,oz --windows 60000 --jobs 22 --tag c4_1_1 --env RX_KP_X=0.5 RX_KI_X=0.5
