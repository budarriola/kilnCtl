"""Self-checks of the ownerkiln fit data steps (docs/sim/data/ownerkiln/fit): relay reconstruction and the on-current column choice."""
import os
import sys

import numpy as np
import pytest

FIT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "..", "docs", "sim", "data", "ownerkiln", "fit")
sys.path.insert(0, FIT)
import relay  # noqa: E402
import power  # noqa: E402


def _synthetic(duty_val=0.5, t_end=6000.0, dt=10.6, phase=17.0):
    """Polls every dt s of a relay that follows the firmware rule with the given window phase."""
    t = np.arange(0.0, t_end, dt)
    duty = np.full_like(t, duty_val)
    on_t = relay.window_on_rule(duty_val)
    rel = ((t - phase) % relay.WINDOW_S) < on_t
    return t, duty, rel, np.ones(len(t), bool)


def test_every_second_is_painted_once_and_chunks_do_not_overlap():
    t, duty, rel, run = _synthetic()
    on, _, _ = relay.reconstruct_relay(t, duty, rel, run, t[-1])
    assert on.max() <= 1.0 + 1e-9
    # the energy equals the duty over the run (30 s of every 60 s window), not more
    assert on.sum() == pytest.approx(0.5 * (t[-1] - t[0]), rel=0.03)


def test_chunk_length_does_not_change_the_result():
    t, duty, rel, run = _synthetic()
    a, _, _ = relay.reconstruct_relay(t, duty, rel, run, t[-1], chunk=1200.0)
    b, _, _ = relay.reconstruct_relay(t, duty, rel, run, t[-1], chunk=6000.0)
    assert abs(a.sum() - b.sum()) <= 0.02 * b.sum()
    assert a.max() <= 1.0 + 1e-9 and b.max() <= 1.0 + 1e-9


def _data(**cols):
    d = {'columns': set(cols)}
    for k in ('z0_zone_amps', 'z1_zone_amps', 'z2_zone_amps', 'ct0_amps', 'ct1_amps', 'ct2_amps', 'z0_amps', 'z1_amps', 'z2_amps'):
        d[k] = np.full(500, np.nan)
    for k, v in cols.items():
        d[k] = np.full(500, v)
    return d


def test_zone_amps_prefers_the_zone_columns():
    d = _data(z0_zone_amps=1.0, z1_zone_amps=2.0, z2_zone_amps=3.0)
    a, src = power.zone_amps(d)
    assert a[0][0] == 3.0 and a[1][0] == 2.0 and a[2][0] == 1.0 and 'zone_amps' in src  # model zone 0 = log zone 2


def test_zone_amps_maps_ct_columns_through_ct_masks_and_refuses_unmapped_zone():
    d = _data(ct0_amps=7.0, ct1_amps=6.0, ct2_amps=14.0)
    a, _ = power.zone_amps(d, ct_masks=[2, 1, 4])   # log zone 0 Top = CT1, 1 Mid = CT0, 2 Bottom = CT2
    assert a[0][0] == 14.0 and a[1][0] == 7.0 and a[2][0] == 6.0
    a, _ = power.zone_amps(d, ct_masks=[4, 1, 3])   # zone order differs from channel order; two channels on the bottom zone sum
    assert a[0][0] == 13.0 and a[1][0] == 7.0 and a[2][0] == 14.0
    with pytest.raises(ValueError):   # a zone without any channel: fail loudly, never guess
        power.zone_amps(d, ct_masks=[2, 0, 4])


def test_ct_masks_from_snapshot_reads_the_zones_configuration(tmp_path):
    import json
    f = tmp_path / "snapshot_start.json"
    f.write_text(json.dumps({"bodies": {"ct_channel_map": {"zone": [3, 2, 1]}, "zones": {"zones": [
        {"index": 0, "ct_mask": 2}, {"index": 1, "ct_mask": 1}, {"index": 2, "ct_mask": 4}]}}}))
    assert power.ct_masks_from_snapshot(str(f)) == [2, 1, 4]   # the relay-index map is ignored
    f.write_text(json.dumps({"bodies": {"zones": {"zones": [{"index": 0, "ct_mask": 2}]}}}))
    assert power.ct_masks_from_snapshot(str(f)) is None


def test_legacy_columns_only_for_the_old_format():
    d = _data(z0_amps=10.0, z1_amps=11.0, z2_amps=12.0)
    a, src = power.zone_amps(d)
    assert a[0][0] == 12.0 and a[1][0] == 10.0 and a[2][0] == 11.0 and 'legacy' in src


def test_no_usable_current_column_fails_loudly():
    with pytest.raises(ValueError):
        power.zone_amps(_data(ct0_amps=7.0, ct1_amps=6.0, ct2_amps=14.0))   # new format, no ct_masks
    with pytest.raises(ValueError):
        power.zone_amps(_data(z0_zone_amps=np.nan, z1_amps=1.0, z0_amps=1.0, z2_amps=1.0))   # zone columns present but empty


def test_refit_refuses_a_run_folder_split_by_a_logger_restart(tmp_path):
    import refit
    (tmp_path / "readings.csv").write_text("t\n1\n")
    refit.refuse_split_run(str(tmp_path))  # one CSV: fine
    (tmp_path / "readings_2.csv").write_text("t\n2\n")
    with pytest.raises(SystemExit) as e:
        refit.refuse_split_run(str(tmp_path))
    assert "readings_2.csv" in str(e.value) and "split by a logger restart" in str(e.value)
    # main() applies it before it copies or reads anything
    old = sys.argv
    sys.argv = ["refit.py", str(tmp_path), "--work", str(tmp_path / "w")]
    try:
        with pytest.raises(SystemExit):
            refit.main()
    finally:
        sys.argv = old
    assert not (tmp_path / "w").exists()
