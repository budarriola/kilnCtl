#!/usr/bin/env python3
"""g4climb autotune matrix (docs/sim/G4CLIMB_STUDY.md): the all-zones autotune from cold on the owner-kiln plant (sim_tube_study ownerreal part, the firmware mode where the first guard
event ends the run) with the element strength KILN_TUBE_PWR on every zone, at the cone 6 and cone 10 test levels, with and without current sensors.
  python g4climb_at.py <dir with kilnctl_host_tests_sim_tube_study.exe> --out at.csv [--jobs 8] [--extra-env K=V ...] [--tag dev]
Simulation only. Parsing reuses docs/sim/data/ownerkiln/ownerkiln_rows.py (firmware flag tables read from the sources at run time)."""
import argparse, csv, itertools, os, re, subprocess, sys, concurrent.futures as cf
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ownerkiln"))
import ownerkiln_rows as ok  # noqa: E402

LEVEL = {"6": "1222.2", "10": "1276.2"}


def one(job):
    exe, d, plant, s, ct, cone, extra, tag = job
    env = dict(os.environ)
    br = plant[3:]
    env.update({"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": LEVEL[cone], "KILN_G1AT_ATONLY": "1",
                "KILN_TUBE_KILNMAX": "1355", "KILN_TUBE_PWR": "%.4f" % s})
    if plant.startswith("z1_"):
        env.update(KILN_ONEZONE="1", KILN_OWNERKILN_ONEZ_TC="mid")
    if ct:
        env.update(KILN_TUBE_CT="1", KILN_ATHIGH_RELIEF="1")
    env.update(extra)
    key = "%s_%s_ct%d_c%s" % (plant, s, ct, cone)
    p = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=3000)
    open(os.path.join(d, key + ".txt"), "w", newline="\n").write("\n".join(l for l in p.stdout.splitlines() if re.match(ok.AT_KEEP, l))[:20000] + "\n")
    o = p.stdout
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", o)
    first = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]", o)
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+) flags (0x\w+)", o)
    r = dict(tag=tag, plant=plant, strength=s, ct=ct, cone=cone)
    if not m:
        r.update(state="NORESULT"); return r
    r.update(state=m.group(2).strip(), end_h=m.group(5), peak=m.group(8), run_flags=ok.decode(int(m.group(3), 16), ok.AZ_FLAGS), reason=m.group(9)[:70],
             kinds="/".join(ok.KINDS.get(x[2], x[2]) for x in k))
    if first:
        r.update(trip_h=first.group(2), who=first.group(3) + " z" + first.group(4), trip=first.group(5)[:90], node_c=first.group(6).strip())
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir"); ap.add_argument("--out", required=True); ap.add_argument("--jobs", type=int, default=8); ap.add_argument("--extra-env", action="append", default=[]); ap.add_argument("--tag", default="dev")
    ap.add_argument("--plants", default="z3_nom,z3_low,z3_asrun,z1_nom"); ap.add_argument("--strengths", default="1.0,0.9,0.8,0.7,0.6"); ap.add_argument("--cts", default="1,0"); ap.add_argument("--cones", default="6,10")
    a = ap.parse_args()
    exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    wd = os.path.splitext(a.out)[0] + "_raw"; os.makedirs(wd, exist_ok=True)
    extra = dict(kv.split("=", 1) for kv in a.extra_env)
    jobs = [(exe, wd, p, float(s), int(c), cn, extra, a.tag) for p, s, c, cn in itertools.product(a.plants.split(","), a.strengths.split(","), a.cts.split(","), a.cones.split(","))]
    cols = ["tag", "plant", "strength", "ct", "cone", "state", "end_h", "peak", "run_flags", "kinds", "reason", "who", "trip_h", "trip", "node_c"]
    with cf.ThreadPoolExecutor(a.jobs) as ex, open(a.out, "w", newline="") as f:
        w = csv.DictWriter(f, cols, extrasaction="ignore"); w.writeheader()
        for r in ex.map(one, jobs):
            w.writerow(r); f.flush()
    print("rows", len(jobs))


if __name__ == "__main__":
    main()
