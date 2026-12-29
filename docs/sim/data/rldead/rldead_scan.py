import os, re, subprocess, sys, csv, itertools, json
from concurrent.futures import ThreadPoolExecutor
EXE = sys.argv[1]; OUT = sys.argv[2]; MODE = sys.argv[3]
JOBS = int(os.environ.get("JOBS", "3"))
KILNS = {
 "nominal": dict(KILN_OWNERREAL_VARIANTS="0"),
 "fast":    dict(KILN_OWNERREAL_VARIANTS="1"),
 "slow":    dict(KILN_OWNERREAL_VARIANTS="2"),
 "own3":    dict(KILN_OWNERREAL_VARIANTS="5"),
 "onezone": dict(KILN_OWNERREAL_VARIANTS="0", KILN_ONEZONE="1"),
 "slowbot1000": dict(KILN_OWNERREAL_VARIANTS="2", KILN_TUBE_CTOT="33000", KILN_TUBE_BIAS="0.06,0.7161,0.9502", KILN_TUBE_TTEST="1000"),
 "slowbot1100": dict(KILN_OWNERREAL_VARIANTS="2", KILN_TUBE_CTOT="33000", KILN_TUBE_BIAS="0.06,0.7161,0.9502", KILN_TUBE_TTEST="1100"),
}
NZ = {"onezone": 1}
def run(job):
    env = dict(os.environ, KILN_TUBE_PART="ownerreal", KILN_G1AT_ATONLY="1")
    env.update(KILNS[job["kiln"]]); env.update(job.get("env", {}))
    if job["ct"] == 0: env["KILN_M1_CT"] = "0"
    if job.get("at") is not None:
        env["KILN_G1AT_RLFAULT"] = "dead:%d:0" % job["zone"]; env["KILN_G1AT_RLAT"] = str(job["at"])
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=900)
    return job, p.stdout + p.stderr
def parse(job, txt):
    r = dict(job); r.pop("env", None)
    m = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s.*?peak (\d+) C, reason "(.*?)"', txt)
    if m: r.update(state=m.group(2), end_s=int(m.group(4)), reason=m.group(6).replace(",", ";")[:70])
    ph = re.search(r"RELAY@(\d+)s", txt); r["relay_start"] = int(ph.group(1)) if ph else ""
    rt = re.search(r"relay ticks (\d+)", txt); r["relay_ticks"] = int(rt.group(1)) if rt else ""
    for z, kind, K, tau, Kp, Ti in re.findall(r"result zone (\d) \(\w+\): kind (\d+) flags 0x[0-9A-F]+ K (\S+) C tau (\S+) s L .*? Kp (\S+) Ti (\S+) s", txt):
        r["z%s"%z] = "%s|%s|%s|%s|%s" % (kind, K, tau, Kp, Ti)
    f = re.search(r'G1AT_RLF kind \d+ zone \d inject_relay_s (\d+) end_tick (\d+) relay_ticks (\d+)', txt)
    if f: r["inj"] = int(f.group(1)); r["fault_to_end"] = int(f.group(3)) - int(f.group(1))
    return r
def jobs():
    if MODE == "healthy":
        for k, ct in itertools.product(KILNS, (1, 0)): yield dict(kiln=k, ct=ct)
    else:
        H = json.load(open("rldead_healthy.json"))
        for k in KILNS:
            L = H[k]; nz = NZ.get(k, 3)
            ats = sorted(set([300, int(0.4*L), int(0.7*L), L-250, L-30]))
            for z, at, ct in itertools.product(range(nz), ats, (1, 0)): yield dict(kiln=k, ct=ct, zone=z, at=at)
if __name__ == "__main__":
    js = list(jobs()); rows = []
    with ThreadPoolExecutor(JOBS) as ex:
        for job, txt in ex.map(run, js): rows.append(parse(job, txt))
    keys = []
    for r in rows:
        for k in r:
            if k not in keys: keys.append(k)
    with open(OUT, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=keys, extrasaction="ignore"); w.writeheader(); w.writerows(rows)
    print("wrote", OUT, len(rows))
