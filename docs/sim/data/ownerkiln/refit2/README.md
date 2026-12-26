# ownerkiln2 refit (OKREFIT, second generation of the owner's kiln plant)

Fit of the complete autotune log of 2026-12-25/26 (23 C to 948 C, 6 h dwell). Answer and tables: `docs/sim/OWNERKILN2_MODEL.md`. Numpy only, PcTools venv Python
(`tools/PcTools/.venv/Scripts/python.exe`); `PYTHONPATH` = `../fit` (the first generation's props, tube, load, power, relay, data30) and this folder.

| File | What |
|---|---|
| `prep_data.py <run folder> <work dir>` | relay reconstruction x measured zone current x 240 V, 30 s bins -> `data30.npz` (the committed `../ownerkiln2_replay.csv` holds the same bins, 2 decimals) |
| `model2.py` | the first generation's `model.py` plus the start temperature `T0` and the factor `xg950` on the loss growth above 950 C (defaults reproduce the first generation) |
| `fit2.py <names> <start values> <iters> <out.json> [pin=value,...]` | bounded Levenberg-Marquardt; `KILN_FIT_DATA` = csv or npz (default the committed csv), `WHOLD=3` weights the bins after 33000 s x3 (used for the nominal fit), `POOL` = worker count. The top zone counts only the part of its error beyond 6 C after 31500 s (thermocouple artefact) |
| `make_params2.py <nominal fit> <as-run fit>` | writes `final_params2.json` (the four brackets) |
| `export2.py final_params2.json <values.inc> <replay.csv> <data>` | writes `firmware/KilnFW/App/test/sim_ownerkiln2_values.inc` and the C gate's replay file |
| `evalfinal.py [final_params2.json]` | residuals per zone and band, old against new (`evalfinal.txt`), climb rates, first responses, hold errors |
| `reach2.py`, `reach_table.py` | full-duty climb and reach (`reach_table.txt`) |

Fits run for the committed values (order of the fitted names in `final_params2.json`): nominal = all structural values free (`M msb hx Fx beta0 mdot ar2 tube_rho xgrow hi off1 off2 L rho_s floor_k lid_k cface`), start from the first fit round, `WHOLD=3`;
asrun = `M msb hx Fx beta0 mdot ar2 tube_rho hi` free with the other values pinned (`xgrow=1`, offsets, wall, capacities of the nominal). Then `make_params2.py`, `export2.py`, `build_host_tests.ps1 -Only '^(sim_ownerkiln2?) '`.
Standard rows: `../ownerkiln2_rows.py <dir with the host test exes> --out ../rows2 --brackets nom,low,high,asrun --old` (plant variant 4; `KILN_OWNERREAL_VARIANTS=4` / `RX_VARIANT=4`; the bracket by `KILN_OWNERKILN_BRACKET`).
