"""Refit the ownerkiln plant from a logged run folder with ONE command (numpy only; run with the PcTools venv Python):

    python docs/sim/data/ownerkiln/fit/refit.py <run folder> --work <scratch dir> [--iters 30] [--starts 6] [--pool 8] [--write-committed]

<run folder> holds readings.csv (kiln_run_logger output) and snapshot_start.json. Steps: copy readings.csv into --work (the logger may still be appending), rebuild the relay
state and the corrected-current heater power (power.py, relay.py), bin to 30 s (data30.py), start from final_params.json plus --starts random log-uniform starts, bounded
Levenberg-Marquardt over the 8 fitted values (fit.py), write refit_params.json, a replay report, ownerkiln_replay.csv (the C gate's data) and sim_ownerkiln_values.inc into --work.
--write-committed copies the three results over the committed files (then re-run build_host_tests.ps1 -Only '^(sim_ownerkiln) ' and update docs/sim/OWNERKILN_MODEL.md).
The fixed priors (wall 3 in K-23, floor and lid multipliers, wire, power curve) are in final_params.json; the hold-out refits of the study use run3.py and holdout.py by hand."""
import argparse, json, os, shutil, sys
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)


def refuse_split_run(run_dir):
    """The logger writes a new readings_N.csv when a restart finds a different CSV header, so a folder with one is a run split over several files; refit reads readings.csv only."""
    import glob
    extra = sorted(glob.glob(os.path.join(run_dir, 'readings_*.csv')))
    if extra:
        raise SystemExit('refused: %s holds %s beside readings.csv (the run was split by a logger restart); refit.py reads readings.csv only. Join the files or point it at a folder with one CSV.' % (run_dir, ', '.join(os.path.basename(x) for x in extra)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('run_dir')
    ap.add_argument('--work', required=True)
    ap.add_argument('--iters', type=int, default=30)
    ap.add_argument('--starts', type=int, default=6)
    ap.add_argument('--pool', type=int, default=8)
    ap.add_argument('--write-committed', action='store_true')
    a = ap.parse_args()
    refuse_split_run(a.run_dir)
    os.makedirs(a.work, exist_ok=True)
    csv_path = os.path.join(a.work, 'readings.csv')
    shutil.copyfile(os.path.join(a.run_dir, 'readings.csv'), csv_path)
    import power, data30
    from load import load
    d = load(csv_path)
    o, st = power.build(d, ct_masks=power.ct_masks_from_snapshot(os.path.join(a.run_dir, 'snapshot_start.json')))
    np.save(os.path.join(a.work, 'P_sec.npy'), o['P_sec'])
    data30.make(path=csv_path, psec=os.path.join(a.work, 'P_sec.npy'), out=os.path.join(a.work, 'data30.npz'))
    os.environ['KILN_FIT_DATA'] = os.path.join(a.work, 'data30.npz')
    import fit
    from multiprocessing import Pool
    p = json.load(open(os.path.join(HERE, 'final_params.json')))
    names, v0, fixed = p['names'], p['values'], p['fixed']
    rng = np.random.default_rng(1)
    starts = [list(v0)]
    for _ in range(a.starts):
        starts.append([float(np.exp(rng.uniform(np.log(max(fit.SPACE[n][0], 1e-3) if fit.SPACE[n][2] else 1.0), np.log(fit.SPACE[n][1])))) if fit.SPACE[n][2]
                       else float(rng.uniform(fit.SPACE[n][0], fit.SPACE[n][1])) for n in names])
    best = None
    with Pool(a.pool) as pool:
        for k, s in enumerate(starts):
            v, rms, _ = fit.lm(names, s, fixed=fixed, iters=a.iters, pool=pool, verbose=False)
            print('start %d rms %.3f' % (k, rms), flush=True)
            if best is None or rms < best[1]:
                best = (v, rms)
    v, rms = best
    on_bound = [n for n, x in zip(names, v) if abs(x - fit.SPACE[n][0]) < 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0]) or abs(x - fit.SPACE[n][1]) < 1e-3 * (fit.SPACE[n][1] - fit.SPACE[n][0])]
    print('best rms %.3f on a bound: %s' % (rms, on_bound))
    fit.report(names, v, fixed, 'refit')
    q = dict(p); q['values'] = [float(x) for x in v]
    out_json = os.path.join(a.work, 'refit_params.json')
    json.dump(q, open(out_json, 'w'), indent=1)
    import subprocess
    out_csv = os.path.join(a.work, 'ownerkiln_replay.csv'); out_inc = os.path.join(a.work, 'sim_ownerkiln_values.inc')
    env = dict(os.environ)
    subprocess.check_call([sys.executable, os.path.join(HERE, 'gen_replay.py'), os.environ['KILN_FIT_DATA'], out_json, out_csv], cwd=HERE, env=env)
    subprocess.check_call([sys.executable, os.path.join(HERE, 'export_inc.py'), out_json, out_inc], cwd=HERE, env=env)
    if a.write_committed:
        shutil.copyfile(out_json, os.path.join(HERE, 'final_params.json'))
        shutil.copyfile(out_csv, os.path.join(HERE, '..', 'ownerkiln_replay.csv'))
        shutil.copyfile(out_inc, os.path.join(HERE, '..', '..', '..', '..', '..', 'firmware', 'KilnFW', 'App', 'test', 'sim_ownerkiln_values.inc'))
        print('committed files overwritten')


if __name__ == '__main__':
    main()
