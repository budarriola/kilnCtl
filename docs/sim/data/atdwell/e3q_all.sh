#!/bin/bash
cd <scratch>
X=<scratch>/build2/kilnctl_host_tests_sim_at_e3q.exe
python e3q_sweep.py $X e3q C0 --jobs 8
KILN_ATD_MIN=60 python e3q_sweep.py $X e3q C1 --jobs 8
KILN_ATD_MIN=45 KILN_ATD_WIN=60 KILN_ATD_PERZ=1 python e3q_sweep.py $X e3q C9 --jobs 8
KILN_ATD_MIN=60 KILN_ATD_PERZ=1 python e3q_sweep.py $X e3q C8 --jobs 8
echo ALLDONE > e3q_done.txt
