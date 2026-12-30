#!/usr/bin/env python3
"""Compact markdown table of the one-zone rows (docs/sim/data/ownerkiln/rows_onez/rows_summary_1z.txt) for docs/sim/OWNERKILN_MODEL.md.
    python docs/sim/data/ownerkiln/onez_table.py [rows_dir]   (writes rows_table.md beside the summary and prints it)"""
import os, re, sys

HERE = os.path.dirname(os.path.abspath(__file__))
D = sys.argv[1] if len(sys.argv) > 1 else os.path.join(HERE, "rows_onez")


def hm_short(s):
    m = re.match(r"(\d+) h (\d+) min", s)
    return "%sh%s" % (m.group(1), m.group(2)) if m else s


def parse(line):
    p = line.split(" | ")
    br = p[0]
    sensor = "on" if "sensor ON" in p[2] else "off"
    kind = p[4]
    return br, sensor, kind, " | ".join(p[5:])


def main():
    out = []
    lines = [l for l in open(os.path.join(D, "rows_summary_1z.txt")).read().splitlines() if l.strip()]
    bo = {"low": 0, "nom": 1, "high": 2, "asrun": 3}

    def key(l):  # bracket, sensor on first, autotune before firings, cone 6 level / cone 6 before the default level / cone 04, without before with the safety thermocouple
        br, sensor, kind, rest = parse(l)
        return (bo.get(br.split(" ")[0], 9), sensor != "on", kind.startswith("FIRING"), "default level" in kind or "cone 04" in kind, "with safety" in kind)
    lines.sort(key=key)
    out.append("### Autotune (one zone, thermocouple mid; time, T_test, true face peak bottom / mid / top, result, gains Kp / Ti, run flags)")
    out.append("")
    out.append("| bracket | sensor | level | end state, time | T_test C | true peak bot / mid / top C | result kind and flags | Kp / Ti s | storable | run flags | guard trip |")
    out.append("|---|---|---|---|---|---|---|---|---|---|---|")
    for l in lines:
        br, sensor, kind, rest = parse(l)
        if not kind.startswith("AUTOTUNE"):
            continue
        m = re.search(r"(DONE|NOT DONE[^,]*|[A-Z ]+), ([\d]+ h \d+ min), T_test (\S+) C, peak.*?run flags (0x\w+) \[([^\]]*)\], reason \"([^\"]*)\"; guard trip: (.*?); results: (.*?); gains computed Kp/Ti: (\S+); storable: ([^|]*?) \| true face peak bottom / mid / top (\S+ / \S+ / \S+) C", " | ".join([kind, rest]).split(" | ", 1)[1] if False else rest)
        lvl = "cone 6 (1222.2 C)" if "cone 6 level" in kind else "default (948.5 C)"
        if not m:
            out.append("| %s | %s | %s | UNPARSED: %s |||||||" % (br.split(" ")[0], sensor, lvl, rest[:100]))
            continue
        st, t, tt, fl, names, reason, trip, res, gains, stor, peaks = m.groups()
        out.append("| %s | %s | %s | %s, %s | %s | %s | %s | %s | %s | %s | %s |" % (br.split(" ")[0], sensor, lvl, st, t, tt, peaks, res, gains, stor.strip(), names, trip))
    out.append("")
    out.append("### Firings (h10, one zone, thermocouple mid; cone error in cones at the thermocouple's true node, then top / mid / bot true sections)")
    out.append("")
    out.append("| bracket | sensor | cone | gains | end state, time | cone at TC | top / mid / bot | peak true top / mid / bot C | trips (guard, time) | abort reason |")
    out.append("|---|---|---|---|---|---|---|---|---|---|")
    for l in lines:
        br, sensor, kind, rest = parse(l)
        if not kind.startswith("FIRING"):
            continue
        cone = "04" if "cone 04" in kind else "6"
        gk = "autotune, with safety TC (J7)" if "with safety thermocouple" in kind else "autotune, no safety TC"
        m = re.search(r"(finished|FAULTED and aborted|ended unfinished), ([\d]+ h \d+ min) \(end of run [^)]*\), cone error at the thermocouple's true node (\S+) \| true sections top / mid / bot (\S+) / (\S+) / (\S+) \(peak true face node top / mid / bot (\S+) / (\S+) / (\S+) C; the thermocouple is the (\w+) section\) \| trips (\d+): (.*?) \| abort reason: (.*?) \| executor zones", rest)
        if not m:
            out.append("| %s | %s | %s | %s | %s |||||| " % (br.split(" ")[0], sensor, cone, gk, rest[:120]))
            continue
        st, t, ctc, a, b, c, pa, pb, pc, sec, nt, trips, abort = m.groups()
        tr = re.sub(r", true sections bot/mid/top then [^:]*:.*?(?=; guard|$)", "", trips) if trips != "none" else "none"
        tr = tr.split(";")[0]
        out.append("| %s | %s | %s | %s | %s, %s | %s | %s / %s / %s | %s / %s / %s | %s | %s |" % (br.split(" ")[0], sensor, cone, gk, st, t, ctc, a, b, c, pa, pb, pc, tr[:90], abort[:60]))
    txt = "\n".join(out) + "\n"
    open(os.path.join(D, "rows_table.md"), "w", newline="\n").write(txt)
    print(txt)


if __name__ == "__main__":
    main()
