#!/bin/bash
cd "$(dirname "$0")"
export EXE=/c/wt/atcandle_out/build/kilnctl_host_tests_sim_tube_study.exe OUT=/c/wt/atcandle_out/runs
for c in "h1a:KILN_AC_SETTLE=3.5,0.15,5,10" "h1b:KILN_AC_SETTLE=4,0.2,5,10" "h1c:KILN_AC_SETTLE=5,0.3,5,10"; do
  ./atcandle_grid.sh "${c%%:*}" "${c#*:}" main 2>&1 | tail -1
done
echo BATCH3 DONE
