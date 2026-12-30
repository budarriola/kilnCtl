CONE04-UNDER data (docs/sim/CONE04_UNDER_STUDY.md). Host simulation only, no kiln access. Base origin/dev b26376203.
profs.txt                         RXPROF lines: 100..108 designed cone 04 schedules (slow 44 / med 60 / fast 100 C/h last rate x hold 0/10/30), 109..111 catalogue BTFB04 / BTSB04 / C04PLTP, 14/15/16 the COUPLING-G4 rows
gen_profiles.py                   designs the peak so the plan's F is 1 (bisect on RX_PLANF_CALC), writes profs.txt; paths are the scratch ones
run.py                            runner (one sim_realexec firing per job line plant,prof[,ENV=V;ENV=V]); plants as COUPLING-G4's runner; needs its gains/ files (docs/sim/data/couplingg4 on the coupling branch, logtune2/gains/L.txt)
profiles_ok3_ok2.csv              24 schedules x ownerkiln3 (own autotune) / ownerkiln2 (L.txt)
gains_seeds_start_noramp_power.csv  gains and plants, start 18 / 28 C, seeds, RX_NORAMP=1 (the finding), power 95 / 90
q2_rerun_dev.csv                  COUPLING-G4 q2 jobs (no coupling) rerun with the dev binary
selfcheck_two_builds.txt          self-check verdicts: dev build "all passed (0 failed)", COUPLING-G4 build "FAILED (59 failed)"
trace_ok3_med10_noramp.csv        RX_TRACE2 of ownerkiln3 med10 with ramp assist off (the finding's firing)
harness_guard_line.txt            the guard line now in sim_realexec.c (after the rx_configure_zones call in rx_fire); refuses a binary whose ramp assist flag is off without RX_NORAMP
Binary: tools build_host_tests.ps1 -Only sim_realexec on a clean dev worktree (self-check passes); env per row as the runner.
