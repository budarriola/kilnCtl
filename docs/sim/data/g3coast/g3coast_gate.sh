#!/bin/bash
# usage: gate.sh <exe> <tag>
EXE=$1; T=$2; D=/c/wt/g3coast_k796fc/docs/sim/data/g3early; N=/c/wt/g3coast_k796fc/docs/sim/data/g3noise
O=/c/wt/g3coast_k796fc_out/$T; mkdir -p $O; export G3E_WORK=/c/wt/g3coast_k796fc_out/work_$T
W=6
python $D/g3early_grid.py $EXE $O/grid.csv --workers $W
python $D/g3early_review2_rows.py $EXE $O/h40.csv h40 --workers $W
python $D/g3early_review2_rows.py $EXE $O/n3p41.csv n3p41 --workers $W
python $D/g3early_review2_rows.py $EXE $O/n3.csv n3 --workers $W
python $D/g3early_weld.py $EXE $O/weld160.csv --workers $W
G3E_PROF=14 python $D/g3early_review_weld.py $EXE $O/rweld14.csv --workers $W
G3E_PROF=15 python $D/g3early_review_weld.py $EXE $O/rweld15.csv --workers $W
python $N/g3noise_weld.py $EXE $O/g3n_weld.csv --modes 0 --budget 100000 --workers $W
echo DONE > $O/done
