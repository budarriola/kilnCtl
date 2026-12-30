cd /c/wt/capg4b_out
for set in pert bo alt21; do
./runjobs.sh /c/wt/capg4_out/hbase/kilnctl_host_tests_sim_realexec.exe jobs_$set.txt A_${set}_dev.csv
./runjobs.sh hv2/kilnctl_host_tests_sim_realexec.exe jobs_$set.txt A_${set}_v1.csv CAPG4_MODE=18
./runjobs.sh hv2/kilnctl_host_tests_sim_realexec.exe jobs_$set.txt A_${set}_v2.csv CAPG4_MODE=192
./runjobs.sh hv2/kilnctl_host_tests_sim_realexec.exe jobs_$set.txt A_${set}_v2r3.csv CAPG4_MODE=192 CAPG4_RISE_C=3
./runjobs.sh hv2/kilnctl_host_tests_sim_realexec.exe jobs_$set.txt A_${set}_v2r4.csv CAPG4_MODE=192 CAPG4_RISE_C=4
done
touch setA.done
