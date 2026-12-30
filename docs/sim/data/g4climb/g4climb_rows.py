#!/usr/bin/env python3
"""g4climb study driver (docs/sim/G4CLIMB_STUDY.md). Fires the REAL profile executor (sim_realexec) on the matrix of plants x element strengths x targets x ramps x current sensor on/off
and writes one CSV row per firing.

  python g4climb_rows.py <dir with kilnctl_host_tests_sim_realexec.exe> --out rows.csv [--jobs 8] [--extra-env K=V ...] [--tag NAME] [--plants a,b] [--strengths 1.0,0.9]

Everything is simulation (host build of the production executor and guards on the owner-kiln plant, docs/sim/OWNERKILN_MODEL.md). Gains are the stored autotune results in
docs/sim/data/ownerkiln (nominal element, the way an aged element is fired with the gains of a new one); the element strength is RX_PWR_X on every zone from the start."""
import argparse, csv, itertools, os, re, subprocess, sys, concurrent.futures as cf

HERE = os.path.dirname(os.path.abspath(__file__))
D = os.path.abspath(os.path.join(HERE, ".."))
OK = os.path.join(D, "ownerkiln")
G3 = os.path.join(D, "g1slow_plants", "R_0_22000.txt")
GAINS_OUT = os.environ.get("G4CLIMB_GAINS", "")  # extra dir with freshly made gains (low bracket, asrun without current sensor)

PROFS = {  # (cone, ramp) -> segment text (rate C/h, target C, hold s); medium = the h10 profiles 15 / 16 of the g1slow plant file
    ("6", "slow"): "100 1112.79333 0 40 1212.79333 600", ("6", "med"): "150 1112.79333 0 60 1212.79333 600", ("6", "fast"): "250 1112.79333 0 100 1212.79333 600",
    ("10", "slow"): "60 120 3600 70 1176.18384 0 40 1276.18384 600", ("10", "med"): "80 120 3600 100 1176.18384 0 60 1276.18384 600", ("10", "fast"): "80 120 3600 150 1176.18384 0 90 1276.18384 600",
}
BASE = {"6": (29, "plain h10 cone 6"), "10": (33, "plain h10 cone 10")}


def gains_file(plant, ct):
    on = "on" if ct else "off"
    if plant.startswith("z3_"):
        br = plant[3:]
        for d in [os.path.join(OK, "rows_r6")]:
            for lvl in ("default_relay", "default_dwellonly", "cone6_relay"):
                f = os.path.join(d, "gains_%s_ct%s_%s.txt" % (br, on, lvl))
                if os.path.exists(f):
                    return f
        if br != "nom":  # the autotune of that bracket returned no gains (REFUSED) or none is stored: fire it with the nominal bracket's gains of the same sensor setting (documented in the study)
            return gains_file("z3_nom", ct)
        raise SystemExit("no gains for %s ct %s" % (plant, on))
    if plant.startswith("z1_"):
        return os.path.join(OK, "rows_onez", "gains_%s_ct%s_1z_mid_cone6_relay.txt" % (plant[3:], on))
    return G3  # small kiln: owner_real nominal plant file


def build_rxfile(path, plant, ct, cone, ramp):
    src = gains_file(plant, ct)
    keep = [l for l in open(src).read().splitlines() if l.startswith("RXPLANT") or l.startswith("RXZ")]
    cn, nm = BASE[cone]
    pl = "RXPROF 99 cone %d xc %d lpc 1.0 planf 1.0 n %d | %s | %s %s" % (cn, cn, len(PROFS[(cone, ramp)].split()) // 3, PROFS[(cone, ramp)], nm, ramp)
    open(path, "w", newline="\n").write("\n".join(keep + [pl]) + "\n")


def row_env(plant, strength, ct):
    e = {"RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": "1355", "RX_PROF": "99"}
    if plant.startswith("z3_"):
        e.update(KILN_OWNERKILN_BRACKET=plant[3:], RX_VARIANT="3")
    elif plant.startswith("z1_"):
        e.update(KILN_OWNERKILN_BRACKET=plant[3:], RX_VARIANT="3", RX_ONEZONE="1", KILN_ONEZONE="1", KILN_OWNERKILN_ONEZ_TC="mid")
    elif plant == "small":
        e.update(RX_VARIANT="0", RX_CTOT_X="0.4", RX_LOSS_X="0.4")
        del e["RX_KILN_MAX"]
    s = strength * (0.4 if plant == "small" else 1.0)
    e["RX_PWR_X"] = "%.4f" % s
    if plant.startswith("z1_"):
        e["RX_FAULT_ZONE"] = "0"  # the one zone
    if not ct:
        e["RX_NOCT"] = "1"
    return e


def climb_c_per_min(trace, zone_hint):
    """executor reading climb over the last 600 s of the trace (first zone with data for hint None: the largest)."""
    try:
        rows = list(csv.DictReader(open(trace)))
    except OSError:
        return None
    if len(rows) < 62:
        return None
    zs = [zone_hint] if zone_hint is not None else [0, 1, 2]
    best = None
    for z in zs:
        try:
            a = float(rows[-61]["m%d" % z]); b = float(rows[-1]["m%d" % z])
        except (KeyError, ValueError):
            continue
        r = (b - a) / 10.0
        best = r if best is None else max(best, r)
    return best


def inj_time_h(trace):
    """first trace row with the injected-fault flag set (hours), or None"""
    try:
        for r in csv.DictReader(open(trace)):
            if r.get("inj") not in (None, "0", ""):
                return float(r["t"]) / 3600.0
    except OSError:
        pass
    return None


def parse(out, trace):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.nainf]+) ([-+\d.nainf]+) ([-+\d.nainf]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    ref = re.search(r"START REFUSED: ([^\n]*)", out)
    res = {"inj_h": "", "delay_min": "", "state": "", "end_h": "", "guard": "", "zone": "", "trip_h": "", "node_c": "", "cone0": "", "cone1": "", "cone2": "", "peak": "", "climb_cpm": "", "note": ""}
    if ref:
        res["state"] = "REFUSED"; res["note"] = ref.group(1)[:80]; return res
    if not (m and r):
        res["state"] = "NORESULT"; res["note"] = out.strip().splitlines()[-1][:80] if out.strip() else "no output"; return res
    fin = re.search(r"FINSHORT ([^\n]*?) zone (\d) at (\d+) s", out)
    trip = re.search(r"TRIP [^\n]*? t=(\d+) s \(([\d.]+) h\) zone (\d) guard (\d+) \(([^)]*)\)[^:\n]*: ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]", out)
    res.update(end_h=m.group(4), cone0=r.group(2), cone1=r.group(3), cone2=r.group(4), peak="/".join(r.group(i) for i in (5, 6, 7)))
    zone = None
    if fin:
        res["state"] = "FINSHORT"; res["guard"] = fin.group(1).strip()[:40]; res["zone"] = fin.group(2); res["trip_h"] = "%.3f" % (int(fin.group(3)) / 3600.0); zone = int(fin.group(2))
    elif m.group(6) == "1":
        res["state"] = "FAULT"
        if trip:
            res["guard"] = "g%s %s" % (trip.group(4), trip.group(5)); res["zone"] = trip.group(3); res["trip_h"] = trip.group(2); res["node_c"] = trip.group(7).strip(); zone = int(trip.group(3))
            res["note"] = trip.group(6)[:90]
        else:
            res["note"] = "fault, no TRIP line"
    elif m.group(5) == "1":
        res["state"] = "FINISHED"
    else:
        res["state"] = "UNFINISHED"
    if trip and not res["node_c"]:
        res["node_c"] = trip.group(7).strip()
    ih = inj_time_h(trace)
    if ih is not None:
        res["inj_h"] = "%.3f" % ih
        end = float(res["trip_h"]) if res["trip_h"] else float(res["end_h"])
        res["delay_min"] = "%.1f" % ((end - ih) * 60.0)
    c = climb_c_per_min(trace, zone) if res["state"] in ("FINSHORT", "FAULT") else None
    res["climb_cpm"] = "" if c is None else "%.3f" % c
    return res


def one(job):
    exe, d, plant, strength, ct, cone, ramp, extra, tag, fault = job
    key = "%s_%s_ct%d_c%s_%s%s" % (plant, strength, int(ct), cone, ramp, ("_" + fault.replace("=", "").replace(",", "_")) if fault else "")
    rxf = os.path.join(d, key + ".rx.txt"); tr = os.path.join(d, key + ".trace.csv")
    build_rxfile(rxf, plant, ct, cone, ramp)
    env = dict(os.environ); env.update(row_env(plant, strength, ct)); env.update(RX_FILE=rxf, RX_TRACE=tr)
    env.update(extra)
    if fault:
        for kv in fault.split(","):
            k, v = kv.split("="); env[k] = v
    p = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=3000)
    open(os.path.join(d, key + ".txt"), "w", newline="\n").write("\n".join(l for l in p.stdout.splitlines() if re.match(r"(ROW |RESULT |TRIP |FINSHORT|START REFUSED|RX_)", l)) + "\n")
    r = parse(p.stdout, tr)
    try:
        os.remove(tr); os.remove(rxf)
    except OSError:
        pass
    r.update(tag=tag, plant=plant, strength=strength, ct=int(ct), cone=cone, ramp=ramp, fault=fault)
    return r


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir"); ap.add_argument("--out", required=True); ap.add_argument("--jobs", type=int, default=8)
    ap.add_argument("--extra-env", action="append", default=[]); ap.add_argument("--tag", default="dev")
    ap.add_argument("--plants", default="z3_nom,z3_low,z3_asrun,z1_nom,small"); ap.add_argument("--strengths", default="1.0,0.9,0.8,0.7,0.6")
    ap.add_argument("--cones", default="6,10"); ap.add_argument("--ramps", default="slow,med,fast"); ap.add_argument("--cts", default="1,0")
    ap.add_argument("--faults", default="", help="semicolon list of K=V,K=V fault env sets; empty = healthy rows")
    a = ap.parse_args()
    exe = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    wd = os.path.splitext(a.out)[0] + "_raw"; os.makedirs(wd, exist_ok=True)
    extra = dict(kv.split("=", 1) for kv in a.extra_env)
    faults = a.faults.split(";") if a.faults else [""]
    jobs = [(exe, wd, p, float(s), bool(int(c)), cn, rp, extra, a.tag, f) for p, s, c, cn, rp, f in itertools.product(a.plants.split(","), a.strengths.split(","), a.cts.split(","), a.cones.split(","), a.ramps.split(","), faults)]
    cols = ["tag", "plant", "strength", "ct", "cone", "ramp", "fault", "state", "guard", "zone", "trip_h", "node_c", "climb_cpm", "inj_h", "delay_min", "end_h", "cone0", "cone1", "cone2", "peak", "note"]
    with cf.ThreadPoolExecutor(a.jobs) as ex, open(a.out, "w", newline="") as f:
        w = csv.DictWriter(f, cols, extrasaction="ignore"); w.writeheader()
        for r in ex.map(one, jobs):
            w.writerow(r); f.flush()
    print("rows", len(jobs))


if __name__ == "__main__":
    main()
