#!/usr/bin/env python3
"""Fit the "ownerkiln" sim plant to a logged run, one command (docs/sim/OWNERKILN_MODEL.md).

    python docs/sim/data/ownerkiln/fit_ownerkiln.py <run folder> --out-dir DIR [--write-committed] [--start-from FIT_OUTPUT.txt]

<run folder> holds readings.csv (kiln_run_logger.ps1 output: per zone temp / commanded duty / amps, run_state).
Round 2: the plant has an outer wall node (K-23 conductivity law); the fits run in parallel (one process each): training bins only with the late climb
(above 255 C) held out, every heating bin with the whole cool-down held out, and every bin (the committed plant). A re-run on the finished cool-down is the same command.
Steps: bin the log to 30 s, scale each zone's commanded duty by its measured element current relative to the hot current,
write ownerkiln_replay.csv (the committed replay data), build the host test sim_ownerkiln, fit the plant twice
(training bins only, with a hold-out stretch reported; then every bin for the committed plant), write
sim_ownerkiln_values.inc (the plant) and sim_ownerkiln_tol.inc (the replay test tolerances, from the final residuals),
rebuild, run the replay test, and write fit_report.txt next to the data.
Re-run tomorrow on the full cool-down with the same command. Reads the log through a copy (the logger may still be appending).
Zone order of the sim: 0 bottom (log z2), 1 middle (log z1), 2 top (log z0).
"""
import argparse, csv, math, os, re, shutil, subprocess, sys, tempfile
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.abspath(os.path.join(HERE, "..", "..", "..", ".."))
TESTDIR = os.path.join(REPO, "firmware", "KilnFW", "App", "test")
BIN_S = 30.0
HOLDOUT_FROM_S = 12000.0  # logger-elapsed seconds: the late climb (about 265 C up) is held out of the first fit
LOG_ZONE = {0: 2, 1: 1, 2: 0}  # sim zone -> log zone


def read_log(run_dir):
    src = os.path.join(run_dir, "readings.csv")
    tmp = os.path.join(tempfile.mkdtemp(prefix="okfit_"), "readings.csv")
    shutil.copyfile(src, tmp)
    with open(tmp, newline="") as f:
        rows = list(csv.DictReader(f))
    shutil.rmtree(os.path.dirname(tmp), ignore_errors=True)
    return rows


def col(rows, k):
    out = np.full(len(rows), np.nan)
    for i, r in enumerate(rows):
        v = r.get(k, "")
        if v not in ("", "None", None):
            try:
                out[i] = float(v)
            except ValueError:
                pass
    return out


def current_curves(rows, t, temps, amps):
    """Per zone: hot on-current (median of amps > 10 A at >= 250 C) and ratio(T) = I(T) / I_hot, piecewise linear through 100 C bins."""
    out = {}
    for z in range(3):
        a, T = amps[z], temps[z]
        ok = (a > 10.0) & np.isfinite(T)
        hot = ok & (T >= 250.0)
        i_hot = float(np.median(a[hot])) if hot.sum() >= 5 else float(np.median(a[ok]))
        xs, ys = [], []
        for lo in range(0, 400, 100):
            m = ok & (T >= lo) & (T < lo + 100)
            if m.sum() >= 5:
                xs.append(lo + 50.0)
                ys.append(float(np.median(a[m])) / i_hot)
        if not xs:
            xs, ys = [0.0], [1.0]
        out[z] = (i_hot, np.array(xs), np.array(ys))
    return out


WINDOW_S = 60.0   # heater_window_ms 60000 (snapshot_start.json)
MIN_ON_S = 10.0   # max(heater_min_on_ms 10000, HEATER_MIN_ON_MS_FLOOR 10000): firmware/KilnFW/App/drivers/control/heater_output.h:49
MIN_OFF_S = 0.1   # heater_min_off_ms 100
RELAY_STATS = {}


def window_on_rule(duty):
    """heater_output.c:98-103 (heater_output_duty_ex): on_ms = (uint32)(duty x window_ms); below min_on it is rendered OFF (not rounded up, not carried over);
    window - on below min_off is rendered full ON. The running min-on hold (heater_output.c:121-131) cannot trigger once every on-time is at least the floor."""
    if not (duty > 0.0):
        return 0.0
    on = math.floor(min(duty, 1.0) * WINDOW_S * 1000.0) / 1000.0
    if on < MIN_ON_S:
        return 0.0
    if WINDOW_S - on < MIN_OFF_S:
        return WINDOW_S
    return on


def reconstruct_relay(t, duty, relay, running, t_end):
    """Delivered heater state per 1 s from the logged duty and the logged relay_on samples (polls about 10.6 s apart).
    1. Window phase: per 20 min chunk, the phase (1 s steps) whose duty-derived windows reproduce most relay samples.
    2. Per window: the on-time of the rule above; where it contradicts the samples inside the window, the on-time (0, or MIN_ON_S..WINDOW_S in 0.5 s steps) with the
       fewest mismatches wins (ties: closest to the rule). Returns (on fraction per 1 s second index, share of samples matched, share matched by the rule alone)."""
    n = int(t_end) + 2
    on_sec = np.zeros(n)
    idx = np.where(running & np.isfinite(duty))[0]
    if len(idx) == 0:
        return on_sec, 1.0, 1.0
    tt, dd, rr = t[idx], duty[idx], relay[idx]
    matched = matched_rule = total = 0
    chunk = 1200.0
    for c0 in np.arange(tt[0], tt[-1] + 1.0, chunk):
        m = (tt >= c0) & (tt < c0 + chunk)
        if m.sum() < 5:
            continue
        tc, dc, rc = tt[m], dd[m], rr[m]
        # duty at the window start: the last poll at or before it
        best = None
        for ph in range(0, int(WINDOW_S)):
            k = np.floor((tc - ph) / WINDOW_S)
            starts = k * WINDOW_S + ph
            j = np.searchsorted(tc, starts, side="right") - 1
            d_at = np.where(j >= 0, dc[np.clip(j, 0, None)], 0.0)
            on_t = np.array([window_on_rule(x) for x in d_at])
            pred = (tc - starts) < on_t
            score = int((pred == rc).sum())
            if best is None or score > best[0]:
                best = (score, ph)
        ph = best[1]
        w0 = math.floor((tc[0] - ph) / WINDOW_S)
        w1 = math.floor((tc[-1] - ph) / WINDOW_S)
        for w in range(int(w0), int(w1) + 1):
            s0 = w * WINDOW_S + ph
            j = np.searchsorted(tc, s0, side="right") - 1
            d0 = dc[j] if j >= 0 else 0.0
            rule = window_on_rule(d0)
            sm = (tc >= s0) & (tc < s0 + WINDOW_S)
            tau, st = tc[sm] - s0, rc[sm]
            def mism(on):
                return int(((tau < on) != st).sum())
            on = rule
            total += len(tau)
            matched_rule += len(tau) - mism(rule)
            if len(tau) and mism(rule) > 0:
                cands = [0.0] + list(np.arange(MIN_ON_S, WINDOW_S + 0.01, 0.5))
                on = min(cands, key=lambda x: (mism(x), abs(x - rule)))
            matched += len(tau) - mism(on)
            a, b = max(s0, 0.0), min(s0 + on, n - 1.0)
            # paint the on interval [s0, s0+on) on the 1 s grid (fractional edge seconds)
            x = a
            while x < b:
                sec = int(math.floor(x))
                if sec >= n:
                    break
                on_sec[sec] += min(b, sec + 1.0) - x
                x = sec + 1.0
    return on_sec, (matched / total if total else 1.0), (matched_rule / total if total else 1.0)


RAW = {0: "ch2_temp_c", 1: "safety_tc_c", 2: "ch1_temp_c"}  # log zone -> raw channel: top = ch2, mid = safety_tc_c (J7), bottom = ch1


def build_dataset(rows):
    t = col(rows, "elapsed_s")
    # Round 3: the fit target is the RAW thermocouple channel for every row, heating and cooling, with no offset. The log's z*_temp_c columns are the firmware's
    # lag-compensated readings (zone = raw + 60 s x slope, residual 0.1 C), which the plant does not model (the closed-loop harnesses add the compensation themselves).
    temps = {z: col(rows, RAW[z]) for z in range(3)}
    duty = {z: np.nan_to_num(col(rows, f"z{z}_duty"), nan=0.0) for z in range(3)}
    duty_cmd = {z: col(rows, f"z{z}_duty") for z in range(3)}
    relay_on = {z: np.array([r.get(f"z{z}_relay_on") == "True" for r in rows]) for z in range(3)}
    running = np.array([r.get("run_state", "") == "running" for r in rows])
    amps = {z: col(rows, f"z{z}_amps") for z in range(3)}
    states = [r.get("run_state", "") for r in rows]
    cur = current_curves(rows, t, temps, amps)
    valid = np.isfinite(temps[0]) | np.isfinite(temps[1]) | np.isfinite(temps[2])
    first = int(np.argmax(valid))
    t0 = t[first]
    # stop: the first row after the run was 'running' whose state is something else
    t_stop = None
    seen = False
    for i, s in enumerate(states):
        if s == "running":
            seen = True
        elif seen and s != "running" and s != "":
            t_stop = t[i]
            break
    global ON_SEC, RELAY_STATS
    ON_SEC = {}
    for lz in range(3):
        ON_SEC[lz], mt, mr = reconstruct_relay(t, duty_cmd[lz], relay_on[lz], running, t[-1])
        RELAY_STATS[lz] = (mt, mr)
    nb = int((t[-1] - t0) // BIN_S)
    recs = []
    for b in range(nb):
        lo, hi = t0 + b * BIN_S, t0 + (b + 1) * BIN_S
        m = (t >= lo) & (t < hi)
        if not m.any():
            continue
        row = {"t": (b + 0.5) * BIN_S, "cool": 1 if (t_stop is not None and 0.5 * (lo + hi) >= t_stop) else 0, "hold": 0}  # the bin that holds the stop is heating or cooling by its centre
        for sz in range(3):
            lz = LOG_ZONE[sz]
            T = temps[lz][m]
            Tm = float(np.nanmean(T)) if np.isfinite(T).any() else -999.0
            i_hot, xs, ys = cur[lz]
            ratio = np.interp(np.where(np.isfinite(T), T, 0.0), xs, ys)
            row[f"d{sz}"] = float(np.mean(duty[lz][m] * ratio))   # commanded duty x I(T)/I_hot (kept for the comparison table)
            row[f"c{sz}"] = row[f"d{sz}"]
            row[f"d{sz}"] = float(np.mean(ON_SEC[lz][int(round(lo)) : int(round(hi))]) * np.mean(ratio)) # DELIVERED fraction from the relay reconstruction x I(T)/I_hot: the heat input of the fit
            row[f"tc{sz}"] = Tm
        row["elapsed"] = lo
        recs.append(row)
    # hold-out: the heating stretch from HOLDOUT_FROM_S to the stop (or to the end of the data)
    for r in recs:
        if not r["cool"] and r["elapsed"] >= HOLDOUT_FROM_S:
            r["hold"] = 1
    return recs, cur, t0, t_stop


def write_replay(recs, cur, t0, t_stop, path, run_dir):
    with open(path, "w", newline="\n") as f:
        f.write("t_s,duty_bot,duty_mid,duty_top,tc_bot,tc_mid,tc_top,cool,holdout\n")
        f.write("# ownerkiln replay data, %.0f s bins of %s (log elapsed %.0f s = t 0; stop at log elapsed %s s). Generated by fit_ownerkiln.py\n" % (BIN_S, os.path.basename(os.path.normpath(run_dir)), t0, "none" if t_stop is None else "%.0f" % t_stop))
        f.write("# duty = DELIVERED on-fraction (heater window rebuilt from the relay_on samples and the logged duty with the firmware rendering rule) x I(T) / I_hot per zone (I_hot bottom/mid/top %.2f / %.2f / %.2f A); zone order bottom, mid, top\n" % (cur[2][0], cur[1][0], cur[0][0]))
        for r in recs:
            f.write("%.0f,%.4f,%.4f,%.4f,%.2f,%.2f,%.2f,%d,%d\n" % (r["t"], r["d0"], r["d1"], r["d2"], r["tc0"], r["tc1"], r["tc2"], r["cool"], r["hold"]))


def energy_table(rows, recs, cur):
    """Delivered energy per hour (kWh, three zones together and per zone) by the two methods: duty x I_hot x 240 V and the relay-based reconstruction x I(T) x 240 V."""
    out = ["ENERGY duty-based (commanded duty x I(T) x 240 V) against relay-based (rebuilt heater windows x I(T) x 240 V), kWh per elapsed hour; hold = data time 5800 to 9400 s"]
    out.append("ENERGY relay reconstruction: share of relay_on samples reproduced (all rule-derived windows / after the relay-wins correction) bottom %.3f / %.3f, mid %.3f / %.3f, top %.3f / %.3f" % (
        RELAY_STATS[2][1], RELAY_STATS[2][0], RELAY_STATS[1][1], RELAY_STATS[1][0], RELAY_STATS[0][1], RELAY_STATS[0][0]))
    pw = [cur[LOG_ZONE[z]][0] * 240.0 for z in range(3)]
    def tot(lo, hi, key):
        e = np.zeros(3)
        for r in recs:
            if lo <= r["t"] < hi:
                for z in range(3):
                    e[z] += r[key + str(z)] * pw[z] * BIN_S / 3.6e6
        return e
    spans = [(h * 3600.0, (h + 1) * 3600.0) for h in range(int(recs[-1]["t"] // 3600.0) + 1)] + [(5800.0, 9400.0), (0.0, 1.0e9)]
    for lo, hi in spans:
        a, b = tot(lo, hi, "c"), tot(lo, hi, "d")
        if a.sum() < 0.005 and b.sum() < 0.005:
            continue
        name = "all" if hi > 1e8 else ("hold 5800-9400 s" if lo == 5800.0 else "hour %d" % (lo // 3600))
        out.append("ENERGY %-17s duty-based %6.3f kWh (bot %.3f mid %.3f top %.3f) | relay-based %6.3f kWh (bot %.3f mid %.3f top %.3f) | relay / duty %.3f" % (name, a.sum(), *a, b.sum(), *b, b.sum() / a.sum() if a.sum() > 0 else float("nan")))
    return out


def ps(args, **kw):
    return subprocess.run(["powershell", "-ExecutionPolicy", "Bypass"] + args, capture_output=True, text=True, **kw)


def build(out_dir):
    r = ps(["-File", os.path.join(TESTDIR, "build_host_tests.ps1"), "-Only", r"kilnctl_host_tests_sim_ownerkiln\.exe", "-OutDir", out_dir])
    exe = os.path.join(out_dir, "kilnctl_host_tests_sim_ownerkiln.exe")
    if not os.path.exists(exe):
        sys.stderr.write(r.stdout[-3000:] + r.stderr[-2000:])
        raise SystemExit("build of sim_ownerkiln failed")
    return exe, r.stdout


def run_exe(exe, env_extra, timeout=3600):
    env = dict(os.environ)
    env.update(env_extra)
    p = subprocess.run([exe], capture_output=True, text=True, env=env, timeout=timeout)
    return p.returncode, p.stdout


def parse_stats(out, label):
    st = {}
    for m in re.finditer(r"STAT %s (\w+) (\w+) n (\d+) rms ([\d.]+) max ([\d.]+) bias ([+-][\d.]+)" % label, out):
        st[(m.group(1), m.group(2))] = (int(m.group(3)), float(m.group(4)), float(m.group(5)), float(m.group(6)))
    return st


def up(x, q):
    return math.ceil(x / q - 1e-9) * q



def power_check(rows, cur):
    """Which energy figure is right: commanded duty x I x 240 V, or the sampled power_w? Totals, and the ratio by total-duty bin (the meter under-reads short pulses)."""
    t = col(rows, "elapsed_s")
    dt = np.diff(t, prepend=t[0])
    dt[0] = 0.0
    pw = np.nan_to_num(col(rows, "power_w"))
    D = np.zeros(len(t)); R = np.zeros(len(t)); A = np.zeros(len(t))
    for lz in range(3):
        i_hot = cur[lz][0]
        D += np.nan_to_num(col(rows, f"z{lz}_duty")) * i_hot * 240.0
        R += np.array([1.0 if r.get(f"z{lz}_relay_on") == "True" else 0.0 for r in rows]) * i_hot * 240.0
        A += np.nan_to_num(col(rows, f"z{lz}_amps")) * 240.0
    out = ["POWER CHECK (kWh over the log): commanded duty x I_hot x 240 V %.2f, relay_on snapshots x I_hot x 240 V %.2f, sum of sampled amps x 240 V %.2f, sampled power_w %.2f" %
           tuple(float(np.sum(x * dt)) / 3.6e6 for x in (D, R, A, pw))]
    for lo, hi in ((0, 1500), (1500, 3000), (3000, 5000), (5000, 7000), (7000, 9000), (9000, 13000)):
        m = (D >= lo) & (D < hi)
        if m.sum() > 5:
            out.append("POWER CHECK total duty power %5d-%5d W: n %4d  duty-based %6.0f W  relay_on %6.0f W  amps-sum %6.0f W  power_w %6.0f W  power_w / duty-based %.2f" % (lo, hi, m.sum(), D[m].mean(), R[m].mean(), A[m].mean(), pw[m].mean(), pw[m].mean() / D[m].mean()))
    return out


def timeline_report(rows, recs, t0, t_stop):
    """True first / last timestamps of the data used (readings.csv time_iso), the heating / cool-down boundary and the span in hours and minutes."""
    t = col(rows, "elapsed_s")
    def iso_at(sec):
        i = int(np.nanargmin(np.abs(t - sec)))
        return rows[i]["time_iso"]
    def hm(sec):
        m = int(round(sec / 60.0))
        return "%d h %02d min" % (m // 60, m % 60)
    last = t[-1]
    return "TIMELINE log rows %d: first %s (elapsed 0 s), last %s (elapsed %.0f s = %s); first valid zone reading %s (elapsed %.0f s); heat stopped %s (elapsed %.0f s); binned data t 0 .. %.0f s; cool-down data %s" % (
        len(rows), rows[0]["time_iso"], rows[-1]["time_iso"], last, hm(last), iso_at(t0), t0, iso_at(t_stop) if t_stop else "none", t_stop or -1, recs[-1]["t"] + t0 - 15.0, hm(last - t_stop) if t_stop else "none")


HOLD_T = (5800.0, 9500.0)  # binned-data seconds: the 120 C hold (measured flat at 117 to 119.5 C), from the end of the ramp to the start of the climb


def hold_report(out):
    """Error during the 120 C hold from the DUMP table of a fit: mean error, worst, and the drift (mean of the last 10 bins minus the mean of the first 10) per zone."""
    rows = []
    for m in re.finditer(r"DUMP (-?[\d.]+) (\d) (\d) \| ([-\d. ]+) \| ([-\d. ]+)", out):
        t = float(m.group(1))
        if HOLD_T[0] <= t <= HOLD_T[1]:
            rows.append((t, [float(v) for v in m.group(4).split()], [float(v) for v in m.group(5).split()]))
    res = []
    for z, zn in enumerate(("bottom", "mid", "top")):
        e = np.array([r[2][z] - r[1][z] for r in rows])
        if len(e) < 20:
            res.append("HOLD %s: too few bins" % zn)
            continue
        res.append("HOLD %s n %d mean error %+.2f worst %.2f drift (last 10 bins minus first 10) %+.2f C; measured start %.1f end %.1f, simulated start %.1f end %.1f" % (
            zn, len(e), e.mean(), np.abs(e).max(), e[-10:].mean() - e[:10].mean(),
            np.mean([r[1][z] for r in rows[:10]]), np.mean([r[1][z] for r in rows[-10:]]), np.mean([r[2][z] for r in rows[:10]]), np.mean([r[2][z] for r in rows[-10:]])))
    return res


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("run_dir")
    ap.add_argument("--out-dir", required=True, help="output folder (fits, builds, report); nothing is written to the repo without --write-committed")
    ap.add_argument("--iters", default="400")
    ap.add_argument("--write-committed", action="store_true", help="write the committed .inc / csv files (default: only the output folder)")
    ap.add_argument("--start-from", default=None, help="a values .inc to start from instead of the committed one (the start chain is recorded in the report)")
    a = ap.parse_args()
    os.makedirs(a.out_dir, exist_ok=True)
    rows = read_log(a.run_dir)
    recs, cur, t0, t_stop = build_dataset(rows)
    csv_path = os.path.join(a.out_dir, "ownerkiln_replay.csv")
    write_replay(recs, cur, t0, t_stop, csv_path, a.run_dir)
    n_cool = sum(r["cool"] for r in recs)
    print("bins %d (heating %d, cooling %d, hold-out %d), stop at log elapsed %s" % (len(recs), len(recs) - n_cool, n_cool, sum(r["hold"] for r in recs), t_stop))
    print("hot on-currents bottom/mid/top: %.2f / %.2f / %.2f A" % (cur[2][0], cur[1][0], cur[0][0]))
    exe, _ = build(os.path.join(a.out_dir, "build"))
    pbase = ",".join("%.1f" % (cur[LOG_ZONE[z]][0] * 240.0) for z in range(3))
    report = power_check(rows, cur) + energy_table(rows, recs, cur)
    import hashlib
    report.append("START CHAIN: %s" % ("from %s (sha1 %s)" % (a.start_from, hashlib.sha1(open(a.start_from, "rb").read()).hexdigest()[:12]) if a.start_from else "the committed sim_ownerkiln_values.inc (sha1 %s) plus 4 fixed splits (st[] in sim_ownerkiln.c)" % hashlib.sha1(open(os.path.join(TESTDIR, "sim_ownerkiln_values.inc"), "rb").read()).hexdigest()[:12]))
    # three fits in parallel, one process each: (1) the late climb held out, (2) the cool-down held out, (3) every bin (the committed plant)
    jobs = {}
    for tag, ho in (("fit1_climb_holdout", "1"), ("fit2_cooldown_holdout", "2"), ("fit3_all", "0")):
        env = dict(os.environ)
        if a.start_from:
            env["OK_START"] = os.path.abspath(a.start_from)
            env["OK_STARTS"] = "1"
        env.update({"OK_FIT": "1", "OK_HOLDOUT": ho, "OK_DATA": csv_path, "OK_ITERS": a.iters, "OK_DUMP": "1", "OK_PBASE": pbase})
        jobs[tag] = subprocess.Popen([exe], stdout=open(os.path.join(a.out_dir, tag + ".txt"), "w"), stderr=subprocess.STDOUT, env=env)
        print("started", tag, "pid", jobs[tag].pid, flush=True)
    for tag, pr in jobs.items():
        pr.wait()
    outs = {tag: open(os.path.join(a.out_dir, tag + ".txt")).read() for tag in jobs}
    report.append(timeline_report(rows, recs, t0, t_stop))
    for tag, title in (("fit1_climb_holdout", "FIT 1 (late climb above 255 C held out; hold-out = that climb)"), ("fit2_cooldown_holdout", "FIT 2 (cool-down held out; hold-out = the cool-down)"), ("fit3_all", "FIT 3 (every bin; the committed plant)")):
        report.append(title)
        report += [l for l in outs[tag].splitlines() if l.startswith(("FITSTART", "PARAM", "STAT"))]
        report += hold_report(outs[tag])
    o2 = outs["fit3_all"]
    inc = re.search(r"INC_BEGIN\n(.*?)INC_END", o2, re.S)
    if not inc:
        sys.stderr.write(o2[-2000:])
        raise SystemExit("no INC block in the fit output")
    all_st = parse_stats(o2, "all")
    tol_rms, tol_max = [[0.0] * 3 for _ in range(2)], [[0.0] * 3 for _ in range(2)]
    for c, ph in enumerate(("heating", "cooling")):
        for z, zn in enumerate(("bottom", "mid", "top")):
            n, rms, mx, _ = all_st.get((ph, zn), (0, 0.0, 0.0, 0.0))
            # tolerance rule: RMS x 1.25 + 0.3 C, worst x 1.25 + 1.0 C (rounded up); no data (no cool-down yet) = loose 10 C so the gate is not vacuous-tight
            tol_rms[c][z] = up(rms * 1.25 + 0.3, 0.1) if n else 10.0
            tol_max[c][z] = up(mx * 1.25 + 1.0, 0.5) if n else 20.0
    tol = "/* GENERATED by fit_ownerkiln.py: RMS x 1.25 + 0.3 C and worst x 1.25 + 1.0 C of the committed fit's residuals over every bin (index 0 heating, 1 cooling; zones bottom, mid, top) */\n"
    tol += "static const double k_ok_tol_rms[2][3] = {%s};\n" % ", ".join("{%s}" % ", ".join("%.1f" % v for v in tol_rms[c]) for c in range(2))
    tol += "static const double k_ok_tol_max[2][3] = {%s};\n" % ", ".join("{%s}" % ", ".join("%.1f" % v for v in tol_max[c]) for c in range(2))
    if not a.write_committed:
        open(os.path.join(a.out_dir, "sim_ownerkiln_values.inc"), "w", newline="\n").write("/* GENERATED by docs/sim/data/ownerkiln/fit_ownerkiln.py. Do not edit by hand. */\n" + inc.group(1))
        open(os.path.join(a.out_dir, "sim_ownerkiln_tol.inc"), "w", newline="\n").write(tol)
        print("committed files untouched (no --write-committed); the fit result is in", a.out_dir)
    else:
        shutil.copyfile(csv_path, os.path.join(HERE, "ownerkiln_replay.csv"))
        open(os.path.join(TESTDIR, "sim_ownerkiln_values.inc"), "w", newline="\n").write("/* GENERATED by docs/sim/data/ownerkiln/fit_ownerkiln.py. Do not edit by hand. */\n" + inc.group(1))
        open(os.path.join(TESTDIR, "sim_ownerkiln_tol.inc"), "w", newline="\n").write(tol)
        exe, _ = build(os.path.join(a.out_dir, "build2"))
        rc, o3 = run_exe(exe, {})
        report.append("REPLAY TEST (committed plant, exit %d)" % rc)
        report += [l for l in o3.splitlines() if l.startswith(("STAT", "sim_ownerkiln", "  FAIL"))]
    open(os.path.join(a.out_dir, "fit_report.txt"), "w").write("\n".join(report) + "\n")
    print("\n".join(report))


if __name__ == "__main__":
    main()
