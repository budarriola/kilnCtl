#!/bin/bash
# Rebuilds the gains/profile files pg_run.py reads (folder G): the g3nomodel generator, then the three cone 04 ramp profiles (951/952/953 = 60/150/300 C/h) and the cone 04/6/10 profiles in the preset files.
# usage: G3_ROOT=<scratch> bash mk_gains.sh   (run from the repository root)
set -e
python docs/sim/data/g3nomodel/scripts/g3nm_gen.py
cat >> $G3_ROOT/g/L.txt <<'EOT'
RXPROF 951 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 2 | 60 956.8 0 60 1056.8 600 | c04 r60
RXPROF 952 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 2 | 150 956.8 0 60 1056.8 600 | c04 r150
RXPROF 953 cone 19 xc 19 lpc 1.82530647 planf 0.999968349 n 2 | 300 956.8 0 60 1056.8 600 | c04 r300
EOT
for f in $G3_ROOT/g/preset_*.txt; do grep -a "^RXPROF 1[456] " $G3_ROOT/g/L.txt >> $f; done
