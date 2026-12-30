LOGTUNE2 data (docs/sim/LOGTUNE2_STUDY.md). Host simulation only; no kiln access.

gains/      RXPLANT/RXZ/RXPROF files in sim zone order (0 bottom, 1 middle, 2 top). L, Ln, Lk, B, W as in the study; *_oz = one-zone variants;
            Lq4/Lq4b/Lq4c = L plus the planned-schedule profiles of question 4 (RXPROF 101.., 201.., 301.., 900 = full power). The RXPLANT line says
            variant 3; the runs override it with RX_VARIANT=4 (ownerkiln2).
patch/      logtune2_harness.patch: test-code patch (sim_plant.c: KILN_TCNOISE_LEVEL ported from commit d6fe9005d; test_profile_executor_prestart.c:
            RX_XZONE_C / RX_XZONE_PERIOD_S turn guard 8 on in sim_realexec). Not applied in the repository.
scripts/    lt2run.py (one firing -> summary dict, reads the 10 s trace), main_matrix.py, ext_matrix.py, q4grid.py, q4b.py, q4c.py (the matrices),
            agg_tables.py, q4_pivot.py, q4b_table.py (tables), verify_sources.py (source byte checks).
results/    runs.csv (every firing of the main and extension matrices: one row per run), tables.md (all cells), q4_schedules.csv, q4_pivot.md,
            q4b/q4c_reachable_plans.md, q5_fullpower.md.
sources.sha256  SHA-256 of the inputs and outputs, checked by scripts/verify_sources.py.

To rerun: apply the patch in a scratch copy of the tree, build sim_realexec with tools/build_host_tests.ps1 -Only sim_realexec -OutDir <scratch>/build
(heavy build slot), set LT2_ROOT to the scratch folder (lt2run.py expects <LT2_ROOT>/build/kilnctl_host_tests_sim_realexec.exe, gains in <LT2_ROOT>/g,
output in <LT2_ROOT>/out and tr), then run the matrices and agg_tables.py.

Negative test of verify_sources.py (tools/negtest.ps1, mutations in a throwaway worktree): see the end of this file.
Negative test done 2026-12-26 with tools/negtest.ps1 (4 mutations: a gains value, a recorded hash, B.txt Kd, a logtune file): ALL_CAUGHT, baseline passed.
