EXE=/c/wt/houtacc_r4c_scratch/b/sim_hout_acc_gains_after.exe
export KILN_HG_LEVEL=90 KILN_HG_STAGGER=1 KILN_HACC_TRACE_RUN=1
for plant in "owner bare 3z:ob3" "owner tube 3z:ot3" "size_20min_1z:s20" "owner bare 1z:ob1"; do
 n="${plant%%:*}"; tag="${plant##*:}"
 for m in dev carry r2 r2k ideal; do
  unset KILN_HACC_NOCARRY KILN_HACC_IDEAL KILN_HACC_R2 KILN_HACC_R2K
  case $m in dev) export KILN_HACC_NOCARRY=1;; r2) export KILN_HACC_R2=1;; r2k) export KILN_HACC_R2=1 KILN_HACC_R2K=1;; ideal) export KILN_HACC_IDEAL=1;; esac
  KILN_HACC_TRACE=t/${tag}_$m KILN_HG_ONLY="$n" ./b/sim_hout_acc_gains_after.exe | grep '^HG' | sed "s/^/$tag $m /"
 done
done
