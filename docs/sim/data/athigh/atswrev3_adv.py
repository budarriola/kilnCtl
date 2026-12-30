import os, re, subprocess, sys, csv, itertools
from concurrent.futures import ThreadPoolExecutor
EXE, OUT = sys.argv[1:3]
FILT = sys.argv[3] if len(sys.argv) > 3 else ""
CAPS = (0, 2, 1)  # KILN_TUBE_RELAYCAP: max simultaneous relays (0 = unlimited)
JOBS = 6
BASE = dict(KILN_TUBE_PART="ownerreal", KILN_G1AT_ATONLY="1", KILN_TUBE_CT="1", KILN_ATHIGH_RELIEF="1")
def jobs():
    plants = {
        "wire8_bot": dict(KILN_TUBE_ZWIRE="8,0,0"),
        "wire8_top": dict(KILN_TUBE_ZWIRE="0,0,8"),
        "wire8_mid": dict(KILN_TUBE_ZWIRE="0,8,0"),
        "od30_bot": dict(KILN_TUBE_ZOD="30,0,0"),
        "wire6_b0.1_bot": dict(KILN_TUBE_ZWIRE="6,0,0", KILN_TUBE_BIAS="0.1,0.7161,0.9502"),
        "wire8_b0.06_bot": dict(KILN_TUBE_ZWIRE="8,0,0", KILN_TUBE_BIAS="0.06,0.7161,0.9502"),
        "pwr0.6_b0.08": dict(KILN_TUBE_PWR="0.6", KILN_TUBE_BIAS="0.08,0.7161,0.9502"),
        "transp60_b0.08": dict(KILN_TUBE_TRANSPORT="60", KILN_TUBE_BIAS="0.08,0.7161,0.9502"),
        "wire14_bot": dict(KILN_TUBE_ZWIRE="14,0,0"),
        "wire14_top": dict(KILN_TUBE_ZWIRE="0,0,14"),
        "pwr0.45_b0.08": dict(KILN_TUBE_PWR="0.45", KILN_TUBE_BIAS="0.08,0.7161,0.9502"),
        "plain": dict(),
    }
    for (pn, pe), T, v, c, nz, cap in itertools.product(plants.items(), (1100, 1200, 1220), (0, 2), (22000, 33000, 44000), ("0.3", "1.0"), CAPS):
        e = dict(pe, KILN_OWNERREAL_VARIANTS=v, KILN_TUBE_CTOT=c, KILN_TUBE_TTEST=T, KILN_TUBE_NOISE=nz, KILN_G1AT_NOISE=nz, KILN_TUBE_RELAYCAP=cap)
        k = "%s_T%d_v%d_c%d_n%s_cap%d" % (pn, T, v, c, nz, cap)
        if FILT in k: yield k, e
def run(j):
    key, e = j
    env = dict(os.environ, **BASE); env.update({k: str(v) for k, v in e.items()})
    env.pop("KILN_G1AT_TOPRATIO", None)
    p = subprocess.run([EXE], env=env, capture_output=True, text=True, errors="replace", timeout=3400)
    return key, p.stdout + p.stderr
rows = []
with ThreadPoolExecutor(JOBS) as ex:
    for key, t in ex.map(run, list(jobs())):
        st = re.search(r'autotune: state (\d+) \((\w+(?: \w+)?)\) flags 0x([0-9A-F]+), ended at (\d+) s', t)
        rs = re.search(r'reason "(.*?)"', t)
        fr = re.search(r'first responses own-relay->\+1C bottom/mid/top (\d+) / (\d+) / (\d+)', t)
        base = dict(key=key, state=st.group(2) if st else "", reason=(rs.group(1)[:70].replace(",", ";") if rs else ""), fr="/".join(fr.groups()) if fr else "")
        found = False
        for m in re.finditer(r"ATRESP cyc (\d+) zone (\d) n (\d+) period (\d+) h ([\d.]+) A (-?[\d.]+) start (\d+) cap (\d) d ([\d.]+) dmax ([\d.]+)", t):
            found = True; h, a = float(m.group(5)), float(m.group(6))
            rows.append(dict(base, cyc=m.group(1), zone=m.group(2), n=m.group(3), period=m.group(4), h=h, A=a, Ah=(a / h if a >= 0 and h > 0 else -1), cap=m.group(8), d=m.group(9), dmax=m.group(10)))
        if not found: rows.append(dict(base, cyc="", zone="", n="", period="", h="", A="", Ah="", cap="", d="", dmax=""))
        print(key, base['state'], base['fr'], base['reason'][:50], flush=True)
with open(OUT, "w", newline="") as fh:
    w = csv.DictWriter(fh, fieldnames=["key","state","reason","fr","cyc","zone","n","period","h","A","Ah","cap","d","dmax"]); w.writeheader(); w.writerows(rows)
print("wrote", OUT, len(rows))
