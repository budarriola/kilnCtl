export KILN_OWNERKILN_BRACKET=${BR:-nom} RX_VARIANT=5 RX_MAX_H=60 RX_KILN_MAX=1355 RX_FILE=$(pwd)/../logtune2/gains/${G:-L}.txt RX_PROF=${PROF:-14} RX_SEED=11 RX_START_C=${START:-18} RX_SUPPLY_AMP=0.01 RX_SUPPLY_SEED=1
exec ${EXE:-/c/wt/g3e_scratch/base}/kilnctl_host_tests_sim_realexec.exe
