#!/usr/bin/env python3
"""G3NOMODEL study library (docs/sim/G3NOMODEL_STUDY.md). Runs the scratch sim_realexec build (thermal_guard.c + sim_realexec.c patched with
docs/sim/data/g3nomodel/g3nomodel_proto.patch.txt; G3NM = bit mask of candidate rules, 0 = production) and parses one summary row per firing.
Env: G3_ROOT = scratch folder (build/kilnctl_host_tests_sim_realexec.exe, g/ = gains files)."""
import os, re, subprocess, tempfile, shutil
ROOT = os.environ.get('G3_ROOT', 'C:/wt/g3nomodel_scratch')
EXE = os.environ.get('G3_EXE', ROOT + '/build/kilnctl_host_tests_sim_realexec.exe')
G = ROOT + '/g/'
RAMP_PROFS = {'r60': 901, 'r150': 902, 'r300': 903, 'unl': 904}
def parse(t):
    r = {}
    m = re.search(r"^ROW .*? end of run (\d+) s = ([\d.]+) h .*finished (\d) faulted (\d)", t, re.M)
    r['end_s'] = int(m.group(1)) if m else -1; r['fin'] = int(m.group(3)) if m else -1; r['flt'] = int(m.group(4)) if m else -1
    tr = re.search(r"^TRIP .*? t=(\d+) s \(([\d.]+) h\) zone (\d+) (guard \d+|Pico S\d+)[^\n]*", t, re.M)
    if tr:
        r['trip_s'] = int(tr.group(1)); r['trip_zone'] = int(tr.group(3)); r['trip_guard'] = tr.group(4)
        nodes = re.findall(r"true sensor node ([-\d.]+) ([-\d.]+) ([-\d.]+)", tr.group(0))
        r['trip_C'] = float(nodes[0][int(tr.group(3))]) if nodes else None
        r['trip_txt'] = 'ct' if 'element current' in tr.group(0) else ('rate' if '(rate' in tr.group(0) else ('margin' if 'possible welded' in tr.group(0) else ''))
    else:
        r['trip_s'] = None; r['trip_zone'] = None; r['trip_guard'] = ''; r['trip_C'] = None; r['trip_txt'] = ''
    m = re.search(r"FAULT injected at (\d+) s \([\d.]+ h\): .*? zone (\d+) at true (-?\d+) C", t)
    r['inj_s'], r['inj_C'] = (int(m.group(1)), int(m.group(3))) if m else (None, None)
    m = re.search(r"^RESULT .*? hours ([\d.]+) cone_bot_mid_top (\S+) (\S+) (\S+)", t, re.M)
    r['hours'] = float(m.group(1)) if m else None
    r['cone'] = (m.group(2), m.group(3), m.group(4)) if m else None
    return r
def run(env_extra, g3nm=0, keep=False):
    env = dict(os.environ, RX_QUIET='1', G3NM=str(g3nm))
    for x in ('RX_ONEZONE', 'RX_NOCT', 'RX_PRESET', 'RX_SENSOR_TAU', 'RX_FAULT', 'RX_FAULT_T', 'RX_FAULT_AT', 'RX_FAULT_HOLD', 'RX_START_C', 'RX_NOMODEL', 'RX_WELD_FRAC', 'RX_SWAP_WITH', 'KILN_OWNERKILN_BRACKET'): env.pop(x, None)
    env.update({k: str(v) for k, v in env_extra.items()})
    cwd = tempfile.mkdtemp(prefix='g3n_')
    try: p = subprocess.run([EXE], env=env, cwd=cwd, capture_output=True, text=True, errors='replace', timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    t = p.stdout + p.stderr
    r = parse(t)
    if keep: r['text'] = t
    return r
