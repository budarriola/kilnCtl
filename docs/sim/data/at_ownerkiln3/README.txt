AT_OWNERKILN3 data (docs/sim/AT_OWNERKILN3_STUDY.md). Host simulation only, no kiln access.

at3_run.py          runner: `at` = all-zones autotune rows (tube-study exe), `fire` = firings with the result's gains (realexec exe); env/extra knobs documented in its header
at3_tables.py, at3_make_tables.py, at3_fire_tables.py, at3_cmp_proto.py, at3_trace.py   tables and the dwell-trend trace
at3_stored.patch.txt   scratch patch (sim_autotune_m1.c): KILN_AT3_VOL / KILN_AT3_STORED enter volume, power, gains, model, loss curve (set L); reverted after the builds
at3_proto_sc.patch.txt scratch patch (autotune_engine_allzones_fit.c): KILN_AT3_SCFRAC (constant second-chance floor) / KILN_AT3_SCRAMP (floor rising from 3 % at 120 min to X at 240 min); reverted
at3_swap.txt        the swap experiment of study section 2
results/            at_rows.jsonl (cold + L-entered rows), fire_v0_*.jsonl (firings, nominal supply), fire_at_rows.jsonl (firings with the autotune seed as supply variation, plus set L / bench gains B),
                    n5/n8.jsonl + fire_v0_n5/n8.jsonl (top thermocouple steps), p1_010 / p1_006 / p2_ramp12 (+ fire_v0_) prototype rows, oz_*.jsonl (one-zone check),
                    e3q_cmp.txt (759-run e3q comparison against the unmodified build), proto_tables.md, tables.md, trend.json, trace_default_cold_seed1_nom.txt
Builds: `firmware/KilnFW/App/test/build_host_tests.ps1 -Only '^(sim_tube_study|sim_realexec|sim_at_e3q) ' -OutDir <scratch>` (apply the two patches first for the L / prototype rows).
Seeds: autotune seed 0 / 1 / 2 = power x1.00 / 0.98 / 1.02 (KILN_TUBE_PWR); firing variations as LOGTUNE2 (RX_SEED, RX_START_C, mains walk). Noise: KILN_TCNOISE_LEVEL=2,A,A,0,500,1.
