# LEADBACK data (docs/sim/LEADBACK_STUDY.md)
1. `G3_ROOT=<dir> python docs/sim/data/g3nomodel/scripts/g3nm_gen.py`, then append `grep "^RXPROF 1[456] " <dir>/g/L.txt` to every `<dir>/g/preset_*.txt`.
2. Apply `leadback_proto.patch.txt` to a scratch copy (adds `#include <stdlib.h>` and the `LB_MODE` switch; never commit it applied), build `sim_realexec` with `firmware/KilnFW/App/test/build_host_tests.ps1 -OutDir <out> -Only sim_realexec`.
3. `lb_width.sh <exe> <dir>/g "m8:LB_MODE=8" ...` (270 rows per variant, resumes), `lb_sub.sh <exe> <dir>/g nosensor|fault ...`, tables with `lb_groups.py name=glob ...`, `lb_cmp.py`, `lb_tab.py`. `LB_MODE` bits: 1 ratchet, 2 slow fall (`LB_RATE`), 4 no cooling of a lead, 8 floor (`LB_FLOOR`), 16 release on a falling laggard (`LB_DROP`).
