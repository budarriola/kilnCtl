#!/bin/bash
# usage: atcandle_grid.sh <name> <ATLOW_ENV> <grid main|real> ; needs EXE, OUT env
name=$1; env_=$2; grid=${3:-main}
export ATHIGH_JOBS=${ATHIGH_JOBS:-8}
export ATLOW_ENV="KILN_TUBE_CT=1;KILN_ATHIGH_RELIEF=1${env_:+;$env_}"
python "$(dirname "$0")/atcandle_run.py" "$EXE" "$OUT/${name}_$grid" "$OUT/${name}_$grid.csv" --firing --grid $grid
