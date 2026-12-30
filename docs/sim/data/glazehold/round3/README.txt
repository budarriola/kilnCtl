GLAZEHOLD-G1 round 3 (docs/sim/GLAZEHOLD_STUDY.md). Host simulation only, no kiln access.
map_all.txt       184 rows (map.txt + map_extra.txt); map_base.csv = dev 2a0bb9dac, map_new.csv = this tree
faults3.txt       225 injections: ok2, large, ok3L x dead,k4,detached,frozen,weld x zones 0..2 x 150,330 (fall), 1500,2430,3600 s (second hold) after the peak hold end (50368, 38642, 71240 s)
f3_base.csv, f3_new.csv   their results (dev, this tree)
plain.py          RXPROF 14 to 16 on five plants, dev against this tree, byte comparison of the sim output
gains: docs/sim/data/couplingg4/gains/ (at_ok3.txt copied as t2.txt, at_large.txt as preset_large.txt) and docs/sim/data/logtune2/gains/L.txt, L_oz.txt, copied into a gains/ folder beside gl_run.py
Runner change: gl_run.py writes one gains file per job (hash of the job line). Before, two jobs of one plant running at once rewrote the file the other was reading and changed cones in rows with identical outcome.
