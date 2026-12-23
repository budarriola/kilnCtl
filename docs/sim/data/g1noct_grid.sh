#!/bin/bash
# G1NOCT study part A/B: extended healthy gain grid on the brtf6 rows (fixed gains, no model, RX_MAX_RAMP=1000).
# Usage: g1noct_grid.sh <sim_realexec.exe (G1WIN instrumented)> <out.csv> [extra env assignments...]   (e.g. G1NOCT=1)
# Plants: s1 = slow x1, s15 = slow x1.5 (RX_CTOT 33000), n = nominal tube lag, f = fast tube lag.
# Per cell and mode (ct = current sensors on, noct = RX_NOCT=1): end, hours, cones, first guard 1 trip, number of would-trip windows (G1WIN lines),
# worst (most negative) slope over all would-trip windows, worst slope over windows the CT relief (g1ct) relieved.
EXE="$1"; OUT="$2"; shift 2
echo "plant,kp,ti_s,mode,end,hours,cone_bot,cone_mid,cone_top,trip,nwin,worst_slope,worst_relieved_slope" > "$OUT"
for plant in s1 s15 n f; do
  case $plant in s1) V=2; C=22000;; s15) V=2; C=33000;; n) V=0; C=22000;; f) V=1; C=22000;; esac
  for kp in 0.01 0.02 0.025 0.03 0.04 0.06; do for ti in 300 600 900 1200 1800 2400; do
    for mode in ct noct; do
      NC=""; [ $mode = noct ] && NC="RX_NOCT=1"
      r=$(env G1WIN=1 RX_ROW=brtf6slow RX_VARIANT=$V RX_CTOT=$C RX_MAX_RAMP=1000 RX_KP=$kp RX_TI_S=$ti RX_QUIET=1 RX_MAX_H=24 $NC "$@" "$EXE" 2>&1)
      fin=$(echo "$r" | grep -a "^ROW" | sed -n 's/.*finished \([01]\) faulted \([01]\).*/\1\2/p')
      case $fin in 10) end=done;; 01) end=fault;; *) end=capped;; esac
      v=($(echo "$r" | grep -a "^RESULT" | sed -n 's/.*hours \([0-9.]*\) cone_bot_mid_top \([-+0-9.]*\) \([-+0-9.]*\) \([-+0-9.]*\) peakS.*/\1 \2 \3 \4/p'))
      d=$(echo "$r" | grep -a "RUN-FAULT" | head -1 | sed -n 's/^TRIP .* t=\([0-9]*\) s .*zone \([0-9]\) guard \([0-9]*\) .*: \(.*\)$/t=\1 z\2 g\3/p')
      st=$(echo "$r" | grep -a "^G1WIN" | awk '{n++; s=$6+0; if(n==1||s<w)w=s; if($16==1){ if(!m||s<rw){rw=s;m=1}}} END{printf "%d,%s,%s", n, (n?w:""), (m?rw:"")}')
      echo "$plant,$kp,$ti,$mode,$end,${v[0]},${v[1]},${v[2]},${v[3]},$d,$st" >> "$OUT"
    done
  done; done
done
