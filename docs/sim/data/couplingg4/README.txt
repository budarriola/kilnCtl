COUPLING-G4 data (docs/sim/COUPLING_G4_STUDY.md). Host simulation only, no kiln access.
cg4_run.py       runner: one sim_realexec firing per job line (jobs_q*.txt); needs the harness switches RX_COUPLING (TCGAP) / RX_TRUTH_COUPLING (sim_realexec.c); the binary must pass the sim_realexec self-check (CONE04-UNDER: the first run of this study used a binary with the ramp assist off; all CSVs here are rerun on a good build)
q2.csv           no stored coupling, autotune gains, cones 04/6/10 x 100/95/90 % x current sensor on/off, 4 plants
q3.csv           coupling sweep 0.05..0.20 (column and row mode) on the autotune gains, all plants; q4.csv, q5.csv, q6.csv ownerkiln3 with L.txt gains, fine steps (q6: ratio 0.105 to 0.115 and row mode at cone 10)
gains/           the autotune results used (RXPLANT/RXZ + RXPROF lines): at_ok3, at_small, at_large; raw tube-study outputs of ownerkiln3 / ownerkiln2 autotunes
truth/           the plants' own coupling (RX_TRUTH_COUPLING)
trace/           ownerkiln3 L.txt cone 10, ratio 0.10 (finishes) and 0.12 (guard 4 at 17.85 h), every 600 s (RX_TRACE2 columns)
e3q_rxz_scratch.patch.txt  scratch patch of sim_autotune_e3q.c (KILN_E3Q_RXZ=1 prints the stored result); reverted, not committed
Autotune rows: tube study KILN_TUBE_PART=ownerreal KILN_OWNERREAL_VARIANTS=4|5 KILN_OWNERKILN_BRACKET=nom KILN_TUBE_REAL_STOP=1 KILN_G1AT_ATONLY=1 KILN_TUBE_KILNMAX=1355 KILN_TUBE_CT=1 KILN_ATHIGH_RELIEF=1;
presets: KILN_E3Q_ONLY=<preset> KILN_E3Q_SEEDS=1|5 KILN_E3Q_RXZ=1 on sim_at_e3q. L.txt = docs/sim/data/logtune2/gains/L.txt plus RXPROF 14-16.
