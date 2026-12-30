#!/usr/bin/env python3
"""G3EARLY review 2: cone error (bottom / middle / top) at the end of a review weld row, for the rows no guard ends (finished runs), per build and per plan, and the same kiln without the weld.
usage: review2_cone.py <rweld csv of the build> <sim_realexec.exe> <plan 14|15> [--limit N]  -> prints one line per finished row: key, cone bot/mid/top with the weld, without the weld (RX_FAULT unset)"""
import sys, os, csv, re, subprocess, tempfile, shutil
HERE = os.path.dirname(os.path.abspath(__file__)); sys.path.insert(0, HERE)
import g3early_review_weld as R
def cone(exe, plant, scen, inj, z, ct, plan, weld=True):
    env = dict(os.environ, RX_QUIET="1", RX_MAX_H="60", RX_SEED=str(R.SEED), RX_NOISE_C="0", RX_FAULT="weld", RX_FAULT_ZONE=str(z))
    env.update(R.PLANTS[plant]); env["RX_PROF"] = str(plan)
    for k, v in R.SCEN[scen].items(): env[k] = v.replace("{z}", str(z))
    if inj == "hold": env["RX_FAULT_HOLD"] = "1"
    elif inj == "t2400": env["RX_FAULT_T"] = "2400"
    elif not scen.startswith("pause"): env["RX_FAULT_AT"] = inj
    if not ct: env["RX_NOCT"] = "1"
    if not weld:
        for k in ("RX_FAULT", "RX_FAULT_ZONE", "RX_FAULT_AT", "RX_FAULT_T", "RX_FAULT_HOLD", "RX_FAULT_PAUSE"): env.pop(k, None)
    for k in [k for k, v in env.items() if v == ""]: del env[k]
    cwd = tempfile.mkdtemp(prefix="g3c_")
    try: pr = subprocess.run([exe], env=env, cwd=cwd, capture_output=True, text=True, errors="replace", timeout=3000)
    finally: shutil.rmtree(cwd, ignore_errors=True)
    m = re.search(r"^RESULT .*? cone_bot_mid_top (\S+) (\S+) (\S+) peakS", pr.stdout + pr.stderr, re.M)
    return "%s / %s / %s" % m.groups() if m else "?"
if __name__ == "__main__":
    csvf, exe, plan = sys.argv[1:4]
    scens = sys.argv[4].split(",") if len(sys.argv) > 4 else ("rate2", "rate4", "aged50", "aged25", "weak50")
    for r in csv.DictReader(open(csvf)):
        if r["trip_guard"] or r["fin"] != "1" or r["scen"] not in scens or r["ct"] != "0": continue
        a = (r["plant"], r["scen"], r["inj"], int(r["zone"]), int(r["ct"]))
        print("%s|%s|%s|z%d|ct%d" % a, "weld:", cone(exe, *a, plan), "no weld:", cone(exe, *a, plan, weld=False), flush=True)
