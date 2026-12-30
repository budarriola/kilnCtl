#!/usr/bin/env python3
"""Short standard set on the second-generation ownerkiln plant (variant 4, docs/sim/OWNERKILN2_MODEL.md). Report only; host simulation, nothing here is verified on the kiln.

    python docs/sim/data/ownerkiln/ownerkiln2_rows.py <dir with the built sim_tube_study.exe and sim_realexec.exe> --out DIR [--brackets nom,low,high,asrun] [--old] [--zones 3|1]

Rows (sensor on = the current-sensor path of every zone, KILN_TUBE_CT=1 with KILN_ATHIGH_RELIEF=1; kiln maximum 1355 C, so the default level is 948.5 C; real guard mode):
  at     the all-zones autotune from cold on the wizard settings, relay as the firmware runs it, at the cone 6 level (t_test_c 1222.2) and at the default level (the helpers of ownerkiln_rows.py).
  fire   h10 firings through the real profile executor (sim_realexec) at cone 04 (profile 14), cone 6 (15) and cone 10 (16). The second-generation plant's autotune returns no gains (REFUSED, no
         dwell result: see the document), so the gains are a FOREIGN set, labelled as such in every row: the relay autotune result of the stock owner_real nominal plant (variant 0, the harness'
         own good-gains source, KILN_TUBE_PART=rehearse), so that rows differ only in the plant.
  --old  also fires the same gains on the first-generation plant (variant 3, nominal bracket) for the before/after comparison.
  --zones 1  the one-zone variant (KILN_ONEZONE=1, thermocouple mid): the autotune rows only.
The cone error is in cones (negative = short); durations in hours and minutes."""
import argparse, importlib.util, os, re, subprocess

HERE = os.path.dirname(os.path.abspath(__file__))
spec = importlib.util.spec_from_file_location("ownerkiln_rows", os.path.join(HERE, "ownerkiln_rows.py"))
R = importlib.util.module_from_spec(spec)
spec.loader.exec_module(R)

PROFILES = (("fire04", 14, "cone 04"), ("fire6", 15, "cone 6"), ("fire10", 16, "cone 10"))


def foreign_gains(tube, out):
    """RXPLANT / RXZ lines of the stock owner_real nominal plant's relay autotune (variant 0), sensor on."""
    env = {"KILN_TUBE_PART": "rehearse", "KILN_OWNERREAL_VARIANTS": "0", "KILN_TUBE_CT": "1", "KILN_REH_ROWS": "B"}
    o = R.run(tube, env, os.path.join(out, "foreign_gains_variant0.txt"), r"(RXPLANT|RXZ )")
    lines = [l for l in o.splitlines() if l.startswith("RXPLANT") or l.startswith("RXZ ")]
    if len(lines) < 4:
        raise SystemExit("no foreign gains: the variant 0 autotune returned none")
    p = os.path.join(out, "foreign_gains_variant0.txt")
    open(p, "w", newline="\n").write("\n".join(lines) + "\n")
    return p


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("exe_dir")
    ap.add_argument("--out", required=True)
    ap.add_argument("--brackets", default="nom")
    ap.add_argument("--zones", default="3", choices=["1", "3"])
    ap.add_argument("--old", action="store_true")
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    tube = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_tube_study.exe")
    rx = os.path.join(a.exe_dir, "kilnctl_host_tests_sim_realexec.exe")
    lines = []
    gains = None if a.zones == "1" else foreign_gains(tube, a.out)
    for br in a.brackets.split(","):
        label = "ownerkiln2 %s | %s | sensor ON | kiln max %s C" % (br, "3 zones" if a.zones == "3" else "1 zone (thermocouple mid)", R.KILN_MAX)
        for level in ("cone6", "default"):
            env = {"KILN_OWNERKILN_BRACKET": br, "KILN_TUBE_PART": "ownerreal", "KILN_OWNERREAL_VARIANTS": "4", "KILN_TUBE_REAL_STOP": "1", "KILN_TUBE_TTEST": R.T_TEST_CONE6,
                   "KILN_G1AT_ATONLY": "1", "KILN_TUBE_KILNMAX": R.KILN_MAX, "KILN_TUBE_CT": "1", "KILN_ATHIGH_RELIEF": "1"}
            if a.zones == "1":
                env.update(KILN_ONEZONE="1", KILN_OWNERKILN_ONEZ_TC="mid")
            if level == "default":
                del env["KILN_TUBE_TTEST"]
            o = R.run(tube, env, os.path.join(a.out, "at_%s_%s_%s.txt" % (br, "1z" if a.zones == "1" else "3z", level)), R.AT_KEEP)
            lvl = "cone 6 level (1222.2 C)" if level == "cone6" else "default level (0.7 x %s = 948.5 C)" % R.KILN_MAX
            lines.append("%s | AUTOTUNE %s | %s" % (label, lvl, R.autotune_row(o, onez=a.zones == "1")))
            print(lines[-1], flush=True)
        if a.zones == "1":
            continue
        plants = [("ownerkiln2 %s" % br, "4", br)] + ([("ownerkiln (first generation) nom", "3", "nom")] if a.old and br == a.brackets.split(",")[0] else [])
        for nm, idx, cone in PROFILES:
            pl = [l for l in open(R.G3).read().splitlines() if l.startswith("RXPROF %d " % idx)]
            gf = os.path.join(a.out, "rxfile_%s.txt" % nm)
            open(gf, "w", newline="\n").write(open(gains).read() + pl[0] + "\n")
            for pname, variant, pbr in plants:
                env = {"KILN_OWNERKILN_BRACKET": pbr, "RX_VARIANT": variant, "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": R.KILN_MAX, "RX_FILE": gf, "RX_PROF": str(idx)}
                o = R.run(rx, env, os.path.join(a.out, "fire_%s_v%s_%s.txt" % (nm, variant, pbr)), R.FIRE_KEEP)
                lines.append("%s | FIRING %s h10 | FOREIGN gains (relay autotune result of the stock owner_real nominal plant) | %s | %s" % (
                    "%s | 3 zones | sensor ON | kiln max %s C" % (pname, R.KILN_MAX), cone, "plant variant " + variant, R.firing_row(o)))
                print(lines[-1], flush=True)
    with open(os.path.join(a.out, "rows_summary2.txt"), "a", newline="\n") as f:
        f.write("\n".join(lines) + "\n")


if __name__ == "__main__":
    main()
