#!/bin/bash
E=C:/wt/leadb2_out5/kilnctl_host_tests_sim_realexec.exe
for v in "$@"; do n=${v%%:*}; m=${v#*:}; /c/wt/leadb2_run.sh $E $n 04 6 10 -- LB_MODE=$m; echo $n > /c/wt/leadb2_rows/done_$n.txt; done
