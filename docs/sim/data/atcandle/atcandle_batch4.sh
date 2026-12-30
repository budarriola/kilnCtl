#!/bin/bash
cd "$(dirname "$0")"
export EXE=/c/wt/atcandle_out/build/kilnctl_host_tests_sim_tube_study.exe OUT=/c/wt/atcandle_out/runs
./atcandle_grid.sh ctl1min "KILN_AC_HOLD_S=3660" main 2>&1 | tail -1
for c in "dev:" "h2_15:KILN_AC_HOLD_S=900" "h2_30:KILN_AC_HOLD_S=1800" "h1b:KILN_AC_SETTLE=4,0.2,5,10" "h2_0:KILN_AC_HOLD_S=0" "ctl1min:KILN_AC_HOLD_S=3660"; do
  ./atcandle_grid.sh "${c%%:*}" "${c#*:}" real 2>&1 | tail -1
done
echo BATCH4 DONE
