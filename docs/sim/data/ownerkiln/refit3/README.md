# ownerkiln3 refit (third generation of the owner's kiln plant)

Fit of the complete autotune log of 2026-12-25/26 INCLUDING its cooldown (23 C to 951 C, 6 h at temperature, 5.9 h of cooldown to 290 C). Answer and tables: `docs/sim/OWNERKILN3_MODEL.md`.
Numpy only, PcTools venv Python; `PYTHONPATH` = `../fit:.`. Reads the same first-generation helpers as `../refit2/` (props, tube, load, power, relay, data30).

| File | What |
|---|---|
| `../refit2/prep_data.py <run folder> <work dir>` | relay reconstruction x measured zone current x 240 V, 30 s bins to the last row of `readings.csv` -> `data30.npz` (2474 bins; the committed `../ownerkiln3_replay.csv` is the 60 s decimation) |
| `model3.py` | `../refit2/model2.py` plus an optional slow heat store per zone (`cs`, `taus`) and `closed_hold` (PI hold at the logged readings from a saved state) |
| `fit3.py <names> <start values> <iters> <out.json> [pin=value,...]` | bounded Levenberg-Marquardt as fit2.py; `KILN_FIT_DATA` = npz/csv, `FITALL=1` fits every bin (default: leave out the climb piece 22000 to 28000 s and the cooldown below 500 C), `DUTYREP` weight of the hold duty residuals (default 200), `POOL` workers |
| `eval3.py <data> <params json> [bracket\|-] [label]` | RMS / mean / worst error per zone and phase (fitted and held-out parts), closed loop hold duty and the middle zone's creep |
| `powerscale3.py <data30.npz>` | free power scale per zone |
| `reach3.py [final_params3.json]` | full power climb and reach of the Python plant |
| `export3.py final_params3.json <values.inc> <replay.csv> <data30.npz> 60` | writes `firmware/KilnFW/App/test/sim_ownerkiln3_values.inc` and `../ownerkiln3_replay.csv` (60 s bins) |
| `run3.py <exe dir> <scratch dir>` | the short repeat set on variant 5 (and variant 4 for comparison): cone 6 / cone 10 firings with the LOGTUNE2 gains, the autotune at the stated and the explicit 981 C level with the dwell duty trend |
| `final_params3.json`, `heldout_fit_params3.json` | the installed fit (all bins) and the fit that did not see the held-out parts |
| `rows3/` | `eval_*.txt` (eval3 output), `fit_runs.txt` (repeated fits, profile, power scale), `results3.json`, `rows_summary3.txt` (run3.py) |
| `sources.sha256` | SHA-256 of the source files of the run and of the generated data |

Fits run for the committed values: see `rows3/fit_runs.txt` (E = installed). Names fitted in E: `M msb hx Fx beta0 mdot ar2 tube_rho xgrow hi L rho_s floor_k lid_k cface cs taus`; pinned: `off1=-1.073 off2=1.757 kscale=1 gleak=0` (the offsets of ownerkiln2).
Then `export3.py`, `build_host_tests.ps1 -Only '^sim_ownerkiln2 '` (the gate `ok3_gate()` in `sim_ownerkiln2.c`).
