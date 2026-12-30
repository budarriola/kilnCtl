#!/bin/bash
# HWINDOW study: window x plant x profile on the real-executor harness (sim_realexec built from the hwindow worktree).
# Usage: hwindow_matrix.sh <sim_realexec.exe> <out.csv> "<windows ms>" ["<min_on ms or empty = production floor>"] [extra env assignments...]
# Plant files: docs/sim/data/g1slow_plants (variant 0 nominal, 1 fast, 2 slow; ctot 22000). Profiles 0/1/2 = cone 04/6/10 hold 0; 14/15/16 = hold 10 min.
EXE="$1"; OUT="$2"; WINS="$3"; MINON="$4"; shift 4
D="$(cd "$(dirname "$0")/.." && pwd)/g1slow_plants"
declare -A NAME=([0]=C04H0 [1]=C6H0 [2]=C10H0 [14]=C04H10 [15]=C6H10 [16]=C10H10)
echo "window_ms,min_on_ms,plant,profile,end,hours,cone_bot,cone_mid,cone_top,trips,first_trip,ons_z0,ons_z1,ons_z2,mean_pulse_s,max_pulse_s,delivered_over_cmd,ripple_S_rms,ripple_S_max,ripple_E_rms,ripple_E_max,hold_S_rms,hold_S_max,hold_E_rms" > "$OUT"
for w in $WINS; do for v in 0 1 2; do for p in 0 1 2 14 15 16; do
  if [ -n "$MINON" ]; then export HW_MINON_MS=$MINON; else unset HW_MINON_MS; fi
  t=$(env HW_WIN_MS=$w RX_MAX_RAMP=1000 RX_FILE="$D/R_${v}_${HW_CT:-22000}.txt" RX_PROF=$p RX_QUIET=1 "$@" "$EXE" 2>&1)
  res=$(echo "$t" | grep -a "^RESULT" | head -1); row=$(echo "$t" | grep -a "^ROW" | head -1)
  fin=$(echo "$row" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
  case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
  h=$(echo "$res" | sed -n 's/.*hours \([0-9.]*\) cone.*/\1/p')
  c=($(echo "$res" | sed -n 's/.*cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) .*/\1 \2 \3/p'))
  tr=$(echo "$res" | sed -n 's/.* trips \([0-9]*\).*/\1/p')
  ft=$(echo "$t" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP [^ ]* t=\([0-9]*\) s .* zone \([0-9]\) guard \([0-9]*\) .*/t=\1 z\2 g\3/p')
  python - "$t" "$w" "${MINON:-10000}" "v${v}" "${NAME[$p]}" "$end" "$h" "${c[0]}" "${c[1]}" "${c[2]}" "$tr" "$ft" >> "$OUT" <<'PY'
import sys,re
t,w,mo,pl,pr,end,h,c0,c1,c2,tr,ft=sys.argv[1:13]
z=[]
for l in t.splitlines():
    m=re.match(r'HWSTAT zone (\d) ons (\S+) on_s (\S+) mean_pulse_s (\S+) max_pulse_s (\S+) cmd_duty_s (\S+) delivered_s (\S+) ripple_rms_S (\S+) max_S (\S+) ripple_rms_E (\S+) max_E (\S+) run_s (\S+) hold_rms_S (\S+) hold_max_S (\S+) hold_rms_E (\S+) hold_n (\S+)',l)
    if m: z.append([float(x) for x in m.groups()[1:]])
if len(z)<3: print(','.join([w,mo,pl,pr,end,h,c0,c1,c2,tr,ft]+['']*13)); sys.exit()
ons=[x[0] for x in z]; on_s=sum(x[1] for x in z); mp=on_s/max(1,sum(ons)); mx=max(x[3] for x in z)
cmd=sum(x[4] for x in z); dl=sum(x[5] for x in z)
rs=sum(x[6] for x in z)/3; ms=max(x[7] for x in z); re_=sum(x[8] for x in z)/3; me=max(x[9] for x in z); hs=sum(x[11] for x in z)/3; hm=max(x[12] for x in z); he=sum(x[13] for x in z)/3
print(','.join(str(v) for v in [w,mo,pl,pr,end,h,c0,c1,c2,tr,ft.replace(',',';'),*[int(o) for o in ons],'%.1f'%mp,'%.0f'%mx,'%.3f'%(dl/cmd if cmd>0 else 0),'%.3f'%rs,'%.2f'%ms,'%.3f'%re_,'%.2f'%me,'%.3f'%hs,'%.2f'%hm,'%.3f'%he]))
PY
done; done; done
