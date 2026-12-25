# ownerkiln fit (current fit)

Python numpy-only model of the owner's kiln (`model.py`, `tube.py`, `props.py`), its fit (`fit.py`, `run3.py`, `holdout.py`), the checks (`validate.py`, `steady.py`)
and the data steps (`load.py`, `relay.py`, `power.py`, `data30.py`). The C plant in `firmware/KilnFW/App/test/sim_plant.c` is a port of `model.py`; the gate
`sim_ownerkiln.c` replays `../ownerkiln_replay.csv` through it and requires it to match `model.py`'s own replay (stored in the same file) within 1 C.
`refit.py` refuses a run folder that also holds a `readings_N.csv` (the logger was restarted with a different CSV header, so the run is split over several files; join or choose one first).
Run everything with the PcTools venv Python (`tools/PcTools/.venv/Scripts/python.exe`): numpy only, no scipy.

Refit from a run folder (one command; the log is read through a copy):

    tools/PcTools/.venv/Scripts/python.exe docs/sim/data/ownerkiln/fit/refit.py <run folder> --work <scratch dir> [--iters 30] [--starts 6] [--pool 8] [--write-committed]

It writes `refit_params.json`, `ownerkiln_replay.csv` and `sim_ownerkiln_values.inc` into the work folder (and over the committed files with `--write-committed`).
Then run `build_host_tests.ps1 -Only '^(sim_ownerkiln) '` and update `docs/sim/OWNERKILN_MODEL.md`.

Other scripts (run from a work folder holding `data30.npz`, with `KILN_FIT_DATA` or the cwd, `PYTHONPATH` = this folder):
`validate.py '<names json>' '<values json>' '<fixed json>' '<brackets json>'` prints replay statistics, the 118 C closed-loop hold, reach and climb of the brackets
(`python_reach.txt` is its output for the committed values), `steady.py` the steady loss by path, `holdout.py` the hold-out sets of the study.
`gen_replay.py` writes the C gate's data, `export_inc.py` the C values. Parameters, bounds and the fixed priors: `final_params.json` and docs/sim/OWNERKILN_MODEL.md.

Round 5 changes: `relay.py` paints every reconstruction window once (the 1200 s chunks used to overlap and counted about 0.55 kWh twice, concentrated in the climb; an
on-fraction above 1 now raises); `power.py` reads `z{i}_zone_amps`, else `ct{i}_amps` summed over each zone's `ct_mask` (from the run folder's `snapshot_start.json`; the `ct_channel_map` zone[] holds relay indices and is not used), else (old logger format only, the
2026-12-24 run) the channel-corrected `z{i}_amps`, and raises when none is usable. `check_holdouts.py` now REFITS the heating-only and the without-late-climb value sets from the
current `final_params.json` and prints each fitted value, the final one beside it and any value on a bound (run it after a refit; no gate runs it; a few minutes).
Self-checks of the data steps: `tools/PcTools/tests/test_ownerkiln_fit.py`. The data of the committed fit is the first 40080 s of the run log (cool-down 6 h 07 min after the heat stop).
