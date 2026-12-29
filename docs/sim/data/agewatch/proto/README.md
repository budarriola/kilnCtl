Python prototype and study scripts for `docs/sim/AGEWATCH_STUDY.md` (phase 1). Scratch paths (`C:\wt\agewatch_s`) are hard-coded and must be adapted to rerun.
- `aw.py`: reads the 10 s trace written by `sim_agewatch.exe` (`RX_TRACE2`), makes the 5 minute windows (`zone_data`).
- `variants.py`: table fit (`fit_table_ref`, `fit_table`) and the two rejected candidates (`fit_lin`).
- `agewatch.py`: `Watch` (reference, per-firing figure, shown power) and `Adjuster` (slow adjustment). This is what the firmware task would port.
- `warnlib.py`: the warning before a start. `evalmeas.py`, `fullmeas.py`, `final_eval.py`, `tables.py`, `evaladj.py`: evaluation. `real.py`: recorded real data (read only).
- `runjobs.py`, `batch*.py`: the job lists that were run (at most 5 simulations at once). `aw_adj_cli.py`: the adjustment between firings, called by the driver.
