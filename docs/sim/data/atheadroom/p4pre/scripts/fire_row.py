import sys, re, os, subprocess
sys.path.insert(0, "C:/wt/atp4pre_zhlzx3/docs/sim/data/ownerkiln")
import ownerkiln_rows as R

def main(at_file, bracket, ct, tag, outdir="C:/wt/atp4pre_scratch/out", exe="C:/wt/atp4pre_scratch/b1/kilnctl_host_tests_sim_realexec.exe"):
    o = open(at_file, errors="replace").read()
    plant = re.search(r"^RXPLANT .*$", o, re.M)
    zl = re.findall(r"^RXZ .*$", o, re.M)
    if not (plant and zl):
        print(tag, "no gains lines"); return
    prof = [l for l in open(R.G3).read().splitlines() if l.startswith("RXPROF 15 ")]
    gf = os.path.join(outdir, "rxfile_%s.txt" % tag)
    open(gf, "w").write(plant.group(0) + "\n" + "\n".join(zl) + "\n" + prof[0] + "\n")
    env = dict(os.environ)
    env.update({"KILN_OWNERKILN_BRACKET": bracket, "RX_VARIANT": "3", "RX_MAX_H": "48", "RX_QUIET": "1", "RX_KILN_MAX": R.KILN_MAX, "RX_FILE": gf, "RX_PROF": "15"})
    if ct == "off":
        env["RX_NOCT"] = "1"
    p = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=7200)
    full = os.path.join(outdir, "fire_%s.full.txt" % tag)
    open(full, "w").write(p.stdout)
    print(tag, "|", R.firing_row(p.stdout))
    lines = [l for l in p.stdout.splitlines() if re.match(R.FIRE_KEEP, l)]
    open(os.path.join(outdir, "fire_%s.txt" % tag), "w").write("\n".join(lines[:400]) + "\n")

if __name__ == "__main__":
    main(*sys.argv[1:5])
