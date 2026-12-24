#!/bin/bash
# g4opt study (docs/sim/data/g4follow, 2026-12-24). usage: opt_job.sh EXE RAWDIR MODE LABEL "ENV assigns"  -> one CSV row on stdout
# MODE: A B A1 B1 C A3 X, see the comments below. EXE = kilnctl_host_tests_sim_realexec.exe of a build with g4follow_unlanded.patch.txt and g4opt_harness.patch.txt applied.
# MODE X = C with the oracle hold-duty ratio model of the plant (MD = directory of opt_model_*.txt) for every row.
# MODE A = dev (RX_G4FOLLOW_OFF=1), B = zone off (RX_G4FOLLOW_OFF=2, no model needed), C = true follow (the patch as it is; built-in rows get RX_RTMODEL, the autotune
# RXZ model of their plant, for ride-through only). WT = worktree whose docs/sim/data/g1slow_plants holds the R_<variant>_<ctot>.txt plant files.
EXE=$1; RAW=$2; MODE=$3; L=$4; ENVS=$5
WT=${WT:-C:/wt/g4opt_v4oimx}
ENVS=${ENVS//<worktree>/$WT}
MD=${MD:-$(cd "$(dirname "$0")" && pwd)}  # directory of the opt_model_*.txt files
# mode -> hand-off switch: A, A1, A3 = RX_G4FOLLOW_OFF=1 (option A); B, B1 = RX_G4FOLLOW_OFF=2 (option B); C, X = the patch as it is (option C)
case $MODE in A|A1|A3) M="RX_G4FOLLOW_OFF=1";; B|B1) M="RX_G4FOLLOW_OFF=2";; C|X) M="";; esac
# mode -> ride-through model: A, B = none (the study's old condition; A is the pin against C0.csv); A1, B1, C = M1, the autotune result of the plant (R_<variant>_22000.txt);
# A3, X = M3, the oracle hold-duty ratio model (opt_model_*.txt). Rows with their own RXZ file (p15n, p15s) already carry M1 in the trunk, so M1 needs no RX_RTMODEL there.
RT=""
case $MODE in
  A1|B1|C)
    case "$ENVS" in
      *RX_ROW=brtf6nom*) RT="RX_RTMODEL=$WT/docs/sim/data/g1slow_plants/R_0_22000.txt";;
      *RX_ROW=brtf6slow*) RT="RX_RTMODEL=$WT/docs/sim/data/g1slow_plants/R_2_22000.txt";;
    esac;;
  A3|X)
    case "$ENVS" in
      *RX_ROW=brtf6nom*) RT="RX_RTMODEL=$MD/opt_model_nom.txt";;
      *RX_ROW=brtf6slow*) RT="RX_RTMODEL=$MD/opt_model_slow.txt";;
      *R_0_22000*) RT="RX_RTMODEL=$MD/opt_model_p15n.txt";;
      *R_2_22000*) RT="RX_RTMODEL=$MD/opt_model_p15s.txt";;
    esac;;
esac
O=$RAW/${MODE}_$(echo "$L" | tr '/ |' '___').txt
PH="RX_PHASE=1"; case "$ENVS" in *RX_NOPHASE*) PH="";; esac # the 48-row matrix of the study ran without RX_PHASE
env $PH RX_QUIET=0 $M $RT $ENVS "$EXE" > "$O" 2>&1
row=$(grep -a '^ROW' "$O"|head -1); res=$(grep -a '^RESULT' "$O"|head -1)
fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
case $fin in 10) end=done;; 01) end=fault;; 00) end=capped;; *) end=refused;; esac
fz=$(grep -a '^FINSHORT' "$O" | sed -n 's/.*zone \([0-9]\) at.*/\1/p'); [ -n "$fz" ] && end=finshort
es=$(echo "$row" | sed -n 's/.*end of run \([0-9]*\) s.*/\1/p')
inj=$(grep -a "^FAULT injected" "$O" | sed -n 's/^FAULT injected at \([0-9]*\) s.*/\1/p')
rf=$(grep -a "RUN-FAULT" "$O" | head -1)
tt=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/\1/p'); g=$(echo "$rf" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*guard \([0-9]*\) .*/g\2/p')
if [ -z "$tt" ]; then pc=$(grep -a "^TRIP.* guard 1[0-9][0-9] " "$O" | head -1); tt=$(echo "$pc" | sed -n 's/^TRIP .* t=\([0-9]*\) s .*/\1/p'); g=$(echo "$pc" | sed -n 's/.*guard \(1[0-9][0-9]\).*/P\1/p'); fi
pk=($(echo "$res" | sed -n 's/.*peakS \([0-9]*\) \([0-9]*\) \([0-9]*\) .*/\1 \2 \3/p'))
h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
rel=$(grep -a -c '^WZRCOMMIT' "$O")
ez=$(grep -a "^G4FOLLOW_ENTER" "$O" | sed -n 's/^G4FOLLOW_ENTER at \([0-9]*\) s zone \([0-9]\).*/\2@\1/p' | tr '\n' '+' | sed 's/+$//'); nent=$(grep -a -c "^G4FOLLOW_ENTER" "$O")
echo "$L,$end,$es,$inj,$tt,$g,${pk[0]},${pk[1]},${pk[2]},${c[0]},${c[1]},${c[2]},$h,$fz,$rel,$ez,$nent"
