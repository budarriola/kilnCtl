NOCTHOT second review (2026-12-27), M4: highest-peer gate against the mean-of-peers gate. Host simulation only (sim_realexec), no kiln.
Columns of every csv: see scripts/m4_run.py. Files: <variant>_<set>.csv with variant base = the code before the package (c0243fb04 plus the one RX_STUCK_AT_INJ harness line),
before = the tip with the mean-of-peers gate (0.85), after = the tip with the highest-peer gate (0.90). cmp_<set>.txt = scripts/m4_cmp.py output. overfire_rows.txt = the rows
above +0.35 cone and hotter than base. pause_*.csv: docs/sim/data/pauseg4/pg_run.py rows, after = this tip, dev = origin/dev babb8a499; pause_compare.txt the differences.
Gains: G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py, then the RXPROF 14/15/16 lines of L.txt appended to the preset_*.txt files.
