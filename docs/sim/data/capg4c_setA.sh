cd /c/wt/capg4c_out
X=hp/kilnctl_host_tests_sim_realexec.exe
for s in pert bo alt21; do ./runjobs.sh /c/wt/capg4b_out/hv2/kilnctl_host_tests_sim_realexec.exe jobs_${s}_abort.txt P1_${s}_m64.csv CAPG4_MODE=64; done
for m in 256 512 1024 2048 768; do
for set in pert bo alt21; do
./runjobs.sh $X jobs_$set.txt A_${set}_m$m.csv CAPG4_MODE=$m
done
./matrix.sh $X B_m$m.csv CAPG4_MODE=$m
done
touch setA.done
for m in 256 512 1024 2048 768; do ./runfaults.sh $X C_m$m.csv CAPG4_MODE=$m; done
touch setC.done
