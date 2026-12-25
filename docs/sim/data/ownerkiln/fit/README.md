# ownerkiln fit (round 4)

Python numpy-only model of the owner's kiln (`model.py`, `tube.py`, `props.py`), its fit (`fit.py`, `run3.py`, `holdout.py`), the checks (`validate.py`, `steady.py`)
and the data steps (`load.py`, `relay.py`, `power.py`, `data30.py`). The C plant in `firmware/KilnFW/App/test/sim_plant.c` is a port of `model.py`; the gate
`sim_ownerkiln.c` replays `../ownerkiln_replay.csv` through it and requires it to match `model.py`'s own replay (stored in the same file) within 1 C.
Run everything with the PcTools venv Python (`tools/PcTools/.venv/Scripts/python.exe`): numpy only, no scipy.

Refit from a run folder (one command; the log is read through a copy):

    tools/PcTools/.venv/Scripts/python.exe docs/sim/data/ownerkiln/fit/refit.py <run folder> --work <scratch dir> [--iters 30] [--starts 6] [--pool 8] [--write-committed]

It writes `refit_params.json`, `ownerkiln_replay.csv` and `sim_ownerkiln_values.inc` into the work folder (and over the committed files with `--write-committed`).
Then run `build_host_tests.ps1 -Only '^(sim_ownerkiln) '` and update `docs/sim/OWNERKILN_MODEL.md`.

Other scripts (run from a work folder holding `data30.npz`, with `KILN_FIT_DATA` or the cwd, `PYTHONPATH` = this folder):
`validate.py '<names json>' '<values json>' '<fixed json>' '<brackets json>'` prints replay statistics, the 118 C closed-loop hold, reach and climb of the brackets
(`python_reach.txt` is its output for the committed values), `steady.py` the steady loss by path, `holdout.py` the hold-out sets of the study.
`gen_replay.py` writes the C gate's data, `export_inc.py` the C values. Parameters, bounds and the fixed priors: `final_params.json` and docs/sim/OWNERKILN_MODEL.md.
