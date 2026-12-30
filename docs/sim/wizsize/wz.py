"""wizsize driver: runs the production sim_at_e3q exe for one named configuration (phase 2: no prototype patch, KILN_WZ* knobs).
usage: python wz.py <group> <outdir>   groups: small, full, owner
Writes <outdir>/<group>_<tag>.json (per-run rows) and .txt (raw stdout). FH_EXE selects the exe."""
import sys, os, json
from drive import run, parse
SMALL = 'small_tau'   # matches the five small_tau* presets; size_20min_1z and small_ ones named below are run via ONLY regex-free prefix
# Phase 2 (production code): the first-heat limit is real firmware; the sim only chooses what the operator "entered".
# KILN_WZ=1 enters the size (volume chosen so the estimate equals the plant's true full-power rate at 10.5 kW);
# KILN_WZ_PERR / KILN_WZ_SERR scale the entered power / volume (a wrong entry); no KILN_WZ = size unknown.
def cfg(wz=1, perr=1.0, serr=1.0):
    e = {}
    if wz:
        e['KILN_WZ'] = 1
        e['KILN_WZ_PERR'] = perr
        e['KILN_WZ_SERR'] = serr
    return e
TAGS = {
 'base': cfg(0),
 'unknown': cfg(0),
 'ok': cfg(1),
 'size_half': cfg(1, serr=0.5),          # entered volume half the real one: rate over-estimated 2x
 'size_double': cfg(1, serr=2.0),        # entered volume twice the real one: rate under-estimated 2x
 'pwr_p30': cfg(1, perr=1.3),
 'pwr_m30': cfg(1, perr=0.7),
 'worst_over': cfg(1, serr=0.5, perr=1.3),   # 2.6x over
 'worst_under': cfg(1, serr=2.0, perr=0.7),  # 0.35x under
 'over4': cfg(1, serr=0.25),
 'under4': cfg(1, serr=4.0),
 'under10': cfg(1, serr=10.0),
}
if __name__ == '__main__':
    group, out = sys.argv[1], sys.argv[2]
    tags = sys.argv[3].split(',')
    os.makedirs(out, exist_ok=True)
    for t in tags:
        env = dict(TAGS[t])
        if group == 'small':
            # the 7 small presets plus nothing else: ONLY is a prefix match in the harness, so run "small_" (7 presets)
            txt = run(env, only='small_', seeds=10, fire=0)
            runs = parse(txt, 10)
        elif group == 'full':
            txt = run(env, only=None, seeds=3, fire=0)
            runs = parse(txt, 3)
        else:
            txt = run(env, only=None, seeds=3, fire=0, set_='owner')
            runs = parse(txt, 3)
        open(f'{out}/{group}_{t}.txt', 'w', errors='ignore').write(txt)
        json.dump(runs, open(f'{out}/{group}_{t}.json', 'w'))
        print(group, t, 'rows', len(runs), flush=True)
