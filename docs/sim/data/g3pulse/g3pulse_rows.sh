#!/bin/bash
# usage: rows.sh <exe> <tag> <set...>   env G3P_PROOF_S passes through
EXE=$1; T=$2; shift 2
D=/c/wt/g3pulse_ua8p7s/docs/sim/data/g3early; O=/c/wt/g3pulse_out/$T; mkdir -p $O
export G3E_WORK=/c/wt/g3pulse_out/work_$T; mkdir -p $G3E_WORK
for S in "$@"; do
 case $S in
  n3p41|h40|n3) python $D/g3early_review2_rows.py $EXE $O/$S.csv $S --workers 6 ;;
  weld160) python $D/g3early_weld.py $EXE $O/weld160.csv --workers 6 ;;
  rweld14) G3E_PROF=14 python $D/g3early_review_weld.py $EXE $O/rweld14.csv --workers 6 ;;
  rweld15) G3E_PROF=15 python $D/g3early_review_weld.py $EXE $O/rweld15.csv --workers 6 ;;
  grid) python $D/g3early_grid.py $EXE $O/grid.csv --workers 6 ;;
 esac
 echo "done $S" >> $O/progress.txt
done
echo ALLDONE >> $O/progress.txt
