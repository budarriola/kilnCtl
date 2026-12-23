cd /c/wt/capg4b_out
./matrix.sh /c/wt/capg4_out/hbase/kilnctl_host_tests_sim_realexec.exe B_dev.csv
./matrix.sh hv2/kilnctl_host_tests_sim_realexec.exe B_v1.csv CAPG4_MODE=18
./matrix.sh hv2/kilnctl_host_tests_sim_realexec.exe B_v2.csv CAPG4_MODE=192
./matrix.sh hv2/kilnctl_host_tests_sim_realexec.exe B_v2r3.csv CAPG4_MODE=192 CAPG4_RISE_C=3
./matrix.sh hv2/kilnctl_host_tests_sim_realexec.exe B_v2r4.csv CAPG4_MODE=192 CAPG4_RISE_C=4
./runfaults.sh /c/wt/capg4_out/hbase/kilnctl_host_tests_sim_realexec.exe C_dev.csv
./runfaults.sh hv2/kilnctl_host_tests_sim_realexec.exe C_v1.csv CAPG4_MODE=18
./runfaults.sh hv2/kilnctl_host_tests_sim_realexec.exe C_v2.csv CAPG4_MODE=192
./runfaults.sh hv2/kilnctl_host_tests_sim_realexec.exe C_v2r3.csv CAPG4_MODE=192 CAPG4_RISE_C=3
./runfaults.sh hv2/kilnctl_host_tests_sim_realexec.exe C_v2r4.csv CAPG4_MODE=192 CAPG4_RISE_C=4
touch setBC.done
