import os, re, subprocess, importlib.util
H = 'C:/wt/atplan_aq6z8r/docs/sim/data/ownerkiln/'
spec = importlib.util.spec_from_file_location("ownerkiln_rows", H + "ownerkiln_rows.py"); R = importlib.util.module_from_spec(spec); spec.loader.exec_module(R)
G3 = R.G3
def fire_from_autotune(exe_dir, out_text, bracket, tag, work, extra=None):
    """firings cone 04 (profile 14) and cone 6 (15) with the gains in the autotune stdout (RXPLANT/RXZ); returns dict of rows or None when no gains"""
    plant = re.search(r"^RXPLANT .*$", out_text, re.M); zl = re.findall(r"^RXZ .*$", out_text, re.M)
    if not plant or not zl: return None
    res = {}
    for nm, idx in (("c04", 14), ("c6", 15)):
        pl = [l for l in open(G3).read().splitlines() if l.startswith("RXPROF %d " % idx)][0]
        f = os.path.join(work, "rx_%s_%s.txt" % (tag, nm)); open(f, "w", newline="\n").write(plant.group(0) + "\n" + "\n".join(zl) + "\n" + pl + "\n")
        env = dict(os.environ); env.update({"KILN_OWNERKILN_BRACKET": bracket, "RX_VARIANT": "4", "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": "1355", "RX_FILE": f, "RX_PROF": str(idx)})
        if extra: env.update(extra)
        p = subprocess.run([os.path.join(exe_dir, "kilnctl_host_tests_sim_realexec.exe")], capture_output=True, text=True, env=env, timeout=3600)
        o = p.stdout
        m = re.search(r"ROW .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", o)
        r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", o)
        ref = re.search(r"START REFUSED: ([^\n]*)", o)
        if ref: res[nm] = {"refused": ref.group(1)[:100]}
        elif m and r: res[nm] = {"fin": m.group(3) == "1", "fault": m.group(4) == "1", "hours": float(r.group(1)), "cone": [float(r.group(i)) for i in (2, 3, 4)], "trips": int(r.group(8))}
        else: res[nm] = {"err": o.strip().splitlines()[-1][:100] if o.strip() else "none"}
    return res
