#!/bin/bash
# one-zone large kiln (KILN_ONEZONE=1): variants nominal/fast/slow x mass 22000/33000 x T 910/1100/1220 (job = v:ct:top:T), main grid driver via --grid list
cd "$(dirname "$0")"
export EXE=/c/wt/atcandle_out/build/kilnctl_host_tests_sim_tube_study.exe OUT=/c/wt/atcandle_out/runs
export ATLOW_JOBS=$(python -c "print(';'.join('%d:%d:stock:%d'%(v,c,t) for v in (0,1,2) for c in (22000,33000) for t in (910,1100,1220)))")
for c in "dev:" "h2_15:KILN_AC_HOLD_S=900" "h2_30:KILN_AC_HOLD_S=1800" "h1b:KILN_AC_SETTLE=4,0.2,5,10" "h2_0:KILN_AC_HOLD_S=0" "ctl1min:KILN_AC_HOLD_S=3660"; do
  n=${c%%:*}; e=${c#*:}
  ./atcandle_grid.sh "$n" "KILN_ONEZONE=1${e:+;$e}" list 2>&1 | tail -1
  mv "$OUT/${n}_list.csv" "$OUT/${n}_1z.csv"
done
echo BATCH5 DONE
