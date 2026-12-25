#!/usr/bin/env python3
"""Standard rows on the ownerkiln plant (report only, docs/sim/OWNERKILN_MODEL.md), round 5b.

    python docs/sim/data/ownerkiln/ownerkiln_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> --out DIR --bracket low|nom|high|asrun
        [--zones 3|1] [--ct on|off] [--rows at,fire,candle]

Plant variant 3 = ownerkiln, the bracket by KILN_OWNERKILN_BRACKET. The real firmware mode (REAL guard mode: the first guard event of the autotune ends the run).
  at      all-zones autotune from cold on the wizard settings at the cone 6 level the real start posted (t_test_c=1222.2, the zones page body; KILN_TUBE_TTEST),
          KILN_TUBE_REAL_STOP=1. The stored result of the plant is printed as RXPLANT/RXZ lines (docs/sim/OWNERKILN_MODEL.md "Rows").
  fire    h10 cone 6 through the real profile executor (sim_realexec) with the gains of the SAME plant, bracket and sensor setting: the relay-checked
          all-zones result, or, when that result is withheld (kind REFUSED, no gains), the dwell-only set of the same plant (a second autotune with the relay
          step skipped, KILN_TUBE_NORELAY=1). The gains source is written on the row. No foreign gains: a row with no gains of its own is not run.
  candle  120 C hold of 1 h, then h10 cone 04 (candle_3z.txt / candle_1z.txt carry the profile line; their gains lines are replaced by the same-plant gains).
--ct on: the current-sensor path on every zone (autotune KILN_TUBE_CT=1, firing the default); off: kiln without sensors (autotune unset, firing RX_NOCT=1).
--zones 1: the kiln as ONE control zone on the three-zone plant (KILN_ONEZONE=1 KILN_ONEZONE_3P=1).
Result flags are decoded with the firmware's own tables (load_flag_tables parses them from the sources at run time, never a hand copy).
The cone error is in CONES (not C). Everything above the measured 598 C is extrapolated."""
import argparse, os, re, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
CTL = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers")
G3 = os.path.join(REPO, "docs", "sim", "data", "g1slow_plants", "R_0_22000.txt")  # only its RXPROF lines (the h10 cone 6 profile) are used
G1 = os.path.join(HERE, "..", "onezone", "reh_v0.txt")                             # only its RXPROF lines
C3 = os.path.join(HERE, "candle_3z.txt")
C1 = os.path.join(HERE, "candle_1z.txt")
T_TEST_CONE6 = "1222.2"  # the stated level of the real run (zones page start body: t_test_c=1222.2 for cone 6)
KINDS = {"0": "NONE", "1": "FULL", "2": "SKIPPED", "3": "QUICK", "4": "REFUSED"}  # AUTOTUNE_AZ_RES_* (autotune_engine.h)


def _table(text, name):
    m = re.search(r"%s\[\]\s*=\s*\{(.*?)\n\};" % name, text, re.S)
    if not m:
        raise RuntimeError("firmware table %s not found" % name)
    return re.findall(r"\{(AUTOTUNE_AZ_\w+),\s*\"(\w+)\"\}", m.group(1))


def load_flag_tables(repo=REPO):
    """({mask: name} of the run flags, {mask: name} of the per-zone result flags), parsed from the firmware: the name tables of the autotune status JSON
    (drivers/http/dashboard_autotune_http.c k_az_flag_names / k_az_res_flag_names) and the masks of drivers/control/autotune_engine.h."""
    ctl = os.path.join(repo, "firmware", "KilnFW", "App", "drivers")
    h = open(os.path.join(ctl, "control", "autotune_engine.h"), encoding="utf-8", errors="replace").read()
    c = open(os.path.join(ctl, "http", "dashboard_autotune_http.c"), encoding="utf-8", errors="replace").read()
    defs = {n: int(v, 16) for n, v in re.findall(r"#define\s+(AUTOTUNE_AZ_(?:FLAG|RF)_\w+)\s+(0x[0-9A-Fa-f]+)u", h)}
    out = []
    for tab in ("k_az_flag_names", "k_az_res_flag_names"):
        d = {}
        for macro, nm in _table(c, tab):
            if macro not in defs:
                raise RuntimeError("%s names %s which autotune_engine.h does not define" % (tab, macro))
            d[defs[macro]] = nm
        out.append(d)
    return out[0], out[1], defs


AZ_FLAGS, RF_FLAGS, _DEFS = load_flag_tables()


def decode(v, table):
    names = [n for b, n in sorted(table.items()) if v & b]
    rest = v & ~sum(table)
    if rest:
        names.append("unnamed_0x%X" % rest)
    return "|".join(names) or "none"


def hm(h):
    m = int(round(h * 60.0))
    return "%d h %02d min" % (m // 60, m % 60)


def run(exe, env, log, keep):
    e = dict(os.environ)
    e.update(env)
    p = subprocess.run([exe], capture_output=True, text=True, env=e, timeout=7200)
    open(log + ".full.tmp", "w").write(p.stdout)
    lines = p.stdout.splitlines()
    kept = [l for l in lines if re.match(keep, l)]
    open(log, "w").write("\n".join(kept[:400]) + "\n")
    os.remove(log + ".full.tmp")
    return p.stdout


AT_KEEP = r"(autotune:|  result zone|  detail zone|  phases|  guard trips|  first responses|RXGAINS|RXPLANT|RXZ |  hold duty|\s+false trip|  autotune did not|ONEZ|  start estimate|\s+(ESP|PICO)|## owner_real|### variant|TRIP|guard )"
FIRE_KEEP = r"(ROW |RESULT |TRIP |PEAK_NODES|START REFUSED|RXPLANT|sim_realexec)"


def autotune_row(out):
    m = re.search(r"autotune: state (\d+) \((\w[\w ]*)\) flags (0x\w+), ended at (\d+) s \(([\d.]+) h\), T_test ([\d.]+|nan) C, dwell (\d+) s, peak ([\d.]+) C, reason \"([^\"]*)\"", out)
    if not m:
        return "no autotune line"
    k = re.findall(r"result zone (\d) \((\w+)\): kind (\d+) flags (0x\w+)", out)
    gains = re.findall(r"result zone \d \(\w+\): kind \d+ flags 0x\w+ K [^ ]+ C tau [^ ]+ s L [^ ]+ s \([^)]*\) Kp ([-\d.nae]+) Ti ([-\d.nae]+) s", out)
    first = re.search(r"false trip t=(\d+) s \(([\d.]+) h\) (ESP|PICO) zone (\d): ([^\n]*?) \[true sensor node ([-\d.nae ]+) C\]", out)
    res = "; ".join("%s=%s [%s]" % (x[1], KINDS.get(x[2], x[2]), decode(int(x[3], 16), RF_FLAGS)) for x in k)
    g = ";".join("%s/%s" % q for q in gains if "nan" not in q[0] and float(q[0]) > 0) or "none"
    return "%s, %s, T_test %s C, peak (hottest sensor) %s C, run flags %s [%s], reason \"%s\"; guard trip: %s; results: %s; stored gains Kp/Ti: %s" % (
        m.group(2), hm(float(m.group(5))), m.group(6), m.group(8), m.group(3), decode(int(m.group(3), 16), AZ_FLAGS), m.group(9),
        ("%s zone %s at %s (%s), true sensor node then %s C" % (first.group(3), first.group(4), hm(float(first.group(2))), first.group(5)[:90], first.group(6))) if first else "none", res, g)


def firing_row(out):
    m = re.search(r"ROW (.*?) \| variant (\d+) .*? end of run (\d+) s = ([\d.]+) h .*? finished (\d) faulted (\d)", out)
    r = re.search(r"RESULT .*? hours ([\d.]+) cone_bot_mid_top ([-+\d.]+) ([-+\d.]+) ([-+\d.]+) peakS ([\d.]+) ([\d.]+) ([\d.]+) trips (\d+)", out)
    t = re.findall(r"TRIP [^\n]*? t=(\d+) s \(([\d.]+) h\) zone (\d) guard (\d+) \(([^)]*)\)[^\[:]*\[true sensor node ([-\d.nae ]+) C\]: ([^\n]*)", out)
    pk = re.search(r"internal mass \(the ware\) peaked at ([\d. ]+) C", out)
    if not (m and r):
        return "no result (%s)" % (out.strip().splitlines()[-1][:160] if out.strip() else "no output")
    trips = "; ".join("zone %s guard %s (%s) at %s s = %s, true sensor node then %s C: %s" % (z, g, nm, s, hm(float(h)), tr, tx[:110]) for s, h, z, g, nm, tr, tx in t[:3]) or "none"
    return "%s, %s, cone error bottom/mid/top %s / %s / %s, peak sensor node %s / %s / %s C, peak ware %s C, trips %s: %s" % (
        "finished" if m.group(5) == "1" else ("FAULTED and aborted" if m.group(6) == "1" else "ended unfinished"), hm(float(r.group(1))), r.group(2), r.group(3), r.group(4),
        r.group(5), r.group(6), r.group(7), pk.group(1).strip().replace("  ", " ") if pk else "n/a", r.group(8), trips)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", required=True)
    ap.add_argument("--bracket", required=True, choices=["low", "nom", "high", "asrun"])
    ap.add_argument("--zones", default="3", choices=["3", "1"])
    ap.add_argument("--ct", default="on", choices=["on", "off"])
    ap.add_argument("--rows", default="at,fire")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    br, z1, ct = a.bracket, a.zones == "1", a.ct == "on"
    tag = "%sz_%s_ct%s" % (a.zones, br, "on" if ct else "off")
    label = "%s | %s zone%s | sensor %s" % (br, a.zones, "" if z1 else "s", "ON" if ct else "OFF")
    rows = a.rows.split(",")
    base = {"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "3", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": T_TEST_CONE6, "KILN_G1AT_ATONLY": "1"}
    if ct:
        base["KILN_TUBE_CT"] = "1"
    if z1:
        base.update(KILN_ONEZONE="1", KILN_ONEZONE_3P="1")
    rxb = {"KILN_OWNERKILN_BRACKET": br, "RX_VARIANT": "3", "RX_MAX_H": "48", "RX_QUIET": "1"}
    if not ct:
        rxb["RX_NOCT"] = "1"
    if z1:
        rxb.update(RX_CTOT="22000", RX_ONEZONE="1", KILN_ONEZONE_3P="1")
    lines = []

    def gains_file(src_kind):
        return os.path.join(a.out, "gains_%s_%s.txt" % (tag, src_kind))

    def autotune(kind):
        """kind: relay | dwellonly (relay step skipped), each at the cone 6 level, or relay_default | dwellonly_default at the default level (no t_test_c)."""
        env = dict(base)
        if kind.endswith("_default"):
            del env["KILN_TUBE_TTEST"]
        if kind.startswith("dwellonly"):
            env["KILN_TUBE_NORELAY"] = "1"
        o = run(tube, env, os.path.join(a.out, "at_%s_%s.txt" % (tag, kind)), AT_KEEP)
        plant = re.search(r"^RXPLANT .*$", o, re.M)
        zl = re.findall(r"^RXZ .*$", o, re.M)
        if plant and zl:
            open(gains_file(kind), "w").write(plant.group(0) + "\n" + "\n".join(zl) + "\n")
        return o, bool(plant and zl)

    gsrc = None
    if "at" in rows or "fire" in rows or "candle" in rows:
        o, ok = autotune("relay")
        if "at" in rows:
            lines.append("%s | AUTOTUNE cone 6 level | %s" % (label, autotune_row(o)))
            print(lines[-1], flush=True)
        gsrc = ("relay-checked result of the cone 6 level autotune", gains_file("relay")) if ok else None
        if "fire" in rows or "candle" in rows:
            for kind, txt in (("dwellonly", "dwell-only set of the cone 6 level autotune (relay result withheld or no relay result)"),
                              ("relay_default", "relay-checked result of the autotune at the DEFAULT level (910 C), because the cone 6 level autotune ended with no gains"),
                              ("dwellonly_default", "dwell-only set of the autotune at the DEFAULT level (910 C)")):
                if gsrc is not None:
                    break
                o2, ok2 = autotune(kind)
                lines.append("%s | AUTOTUNE %s | %s" % (label, kind, autotune_row(o2)))
                print(lines[-1], flush=True)
                gsrc = (txt, gains_file(kind)) if ok2 else None
    for key, prof, pf in (("fire", "15", G1 if z1 else G3), ("candle", "0", C1 if z1 else C3)):
        if key not in rows:
            continue
        if gsrc is None:
            lines.append("%s | %s | NOT RUN: this plant produced no gains in any autotune variant (cone 6 or default level, relay or dwell-only)" % (label, key.upper()))
            print(lines[-1], flush=True)
            continue
        prof_lines = [l for l in open(pf).read().splitlines() if l.startswith("RXPROF %s " % prof)]
        if len(prof_lines) != 1:
            raise SystemExit("profile line %s not found in %s" % (prof, pf))
        gf = os.path.join(a.out, "rxfile_%s_%s.txt" % (key, tag))
        open(gf, "w").write(open(gsrc[1]).read() + prof_lines[0] + "\n")
        o = run(rx, dict(rxb, RX_FILE=gf, RX_PROF=prof if key == "fire" else "0"), os.path.join(a.out, "%s_%s.txt" % (key, tag)), FIRE_KEEP)
        lines.append("%s | %s (gains: %s) | %s" % (label, "FIRING cone 6" if key == "fire" else "CANDLE", gsrc[0], firing_row(o)))
        print(lines[-1], flush=True)
    with open(os.path.join(a.out, "rows_summary.txt"), "a") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
