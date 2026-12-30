#!/bin/bash
# usage: run1.sh EXE LABEL [ENV=val ...]  -> one CSV line: label,end,hours,cone_b,cone_m,cone_t,fault_t,fault_guard,g4peak,release_reasons
EXE=$1; L=$2; shift 2
RAWD=${RAWD:-/c/wt/capg4c_out/raw}; mkdir -p $RAWD
O=$RAWD/$(echo "$L" | tr '/ ' '__').txt
env RX_G4PEAK=1 RX_PHASE=1 RX_QUIET=0 "$@" "$EXE" > "$O" 2>&1
row=$(grep -a '^ROW' "$O"|head -1); res=$(grep -a '^RESULT' "$O"|head -1)
fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
case $fin in 10) end=done;; 01) end=fault;; 00) end=capped;; *) end=refused;; esac
h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
ft=$(grep -a "RUN-FAULT" "$O" | head -1 | sed -n 's/^TRIP [^ ]* t=\([0-9]*\) s .* guard \([0-9]*\) (\([^)]*\)).*/\1,g\2/p')
[ -z "$ft" ] && ft=","
pk=$(grep -a '^G4PEAK' "$O" | awk '{printf "%s/%s/%s u%s/%s/%s",$3,$4,$5,$10,$11,$12}')
rr=$(grep -a '^WZRCOMMIT' "$O" | sed -n 's/.*seg \([0-9]*\) dwelling \([01]\) reason \([0-9]*\).*/\3/p' | tr '\n' '+' | sed 's/+$//')
echo "$L,$end,$h,${c[0]},${c[1]},${c[2]},$ft,$pk,$rr"
