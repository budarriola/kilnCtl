"""test_cfg_convert.py -- tests for kilnctrl.cfg_convert, the host-side
kiln backup-package version converter (see that module's docstring for the
"why"). Most fixtures under tests/fixtures/cfg_convert/ are SYNTHESIZED (see
that directory's README.md); v4_bench1_2026-09-16.json is a real
`GET /api/backup/export` capture from the bench board (protocol_version 12,
firmware commit d459d124), confirmed by hand to carry no calibration keys
(bench has no CT fitted) and no credential-shaped keys before it was ever
committed.

Must be run through the pytest runner, per CLAUDE.md's standing note that
plain unittest spuriously fails four PcTools tests.
"""
import json
from pathlib import Path

import pytest

from kilnctrl import cfg_convert

FIXTURES = Path(__file__).parent / "fixtures" / "cfg_convert"


def _load(name: str) -> dict:
    return cfg_convert.load_package((FIXTURES / name).read_text(encoding="utf-8"))


def test_load_rejects_non_backup_document():
    with pytest.raises(cfg_convert.CfgConvertError):
        cfg_convert.load_package(json.dumps({"kind": "not_a_backup", "version": 1}))


def test_load_rejects_forbidden_credential_key():
    doc = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    doc["kiln_auth"] = {"ssid": "whatever"}
    with pytest.raises(cfg_convert.CfgConvertError, match="forbidden key"):
        cfg_convert.load_package(json.dumps(doc))


def test_load_rejects_nested_ssid_key():
    doc = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    doc["zones"][0]["ssid"] = "HomeWifi"
    with pytest.raises(cfg_convert.CfgConvertError, match="forbidden key"):
        cfg_convert.load_package(json.dumps(doc))


def test_same_version_round_trip_is_lossless():
    doc = _load("v4_synthesized.json")
    out, report = cfg_convert.convert(doc, 4)
    assert out == doc
    assert not report.lossy


def test_forward_v1_to_v4_never_fabricates_new_zone2_fields():
    """v1 zones never had a coupling row, guard_* block, etc. Converting
    forward must never invent values for keys that were never in the
    source -- they must simply be absent in the output, not defaulted to
    0/false."""
    doc = _load("v1_synthesized.json")
    out, report = cfg_convert.convert(doc, 4)
    z1 = out["zones"][1]
    for key in ("name", "guard_wrong_dir_window_s", "fuzzy_strength_pct", "coupling_c0"):
        assert key not in z1, f"{key} must not be fabricated for a v1-sourced zone"


def test_never_fabricates_calibration():
    """normal_current_a must never appear on a zone that did not carry it in
    the source, at any target version, in either direction."""
    doc = _load("v4_synthesized.json")
    assert "normal_current_a" not in doc["zones"][1]
    for target in (1, 2, 3, 4):
        out, report = cfg_convert.convert(doc, target)
        assert "normal_current_a" not in out["zones"][1], (
            f"target v{target} fabricated a calibration value for zone 1"
        )
    # And the one zone that DID have it keeps the exact same value, never
    # re-derived.
    out, _ = cfg_convert.convert(doc, 4)
    assert out["zones"][0]["normal_current_a"] == doc["zones"][0]["normal_current_a"]


def test_never_fabricates_safety_i_normal_a():
    """safety_i_normal_a (the Pico's own S14/S15 arming baseline, added to
    the backup document 2026-09-16) is the same never-fabricate hazard as
    normal_current_a under a different key -- a zone lacking it in the
    source must never gain it at any target version."""
    doc = _load("v4_synthesized.json")
    assert "safety_i_normal_a" not in doc["zones"][1]
    for target in (1, 2, 3, 4):
        out, report = cfg_convert.convert(doc, target)
        assert "safety_i_normal_a" not in out["zones"][1], (
            f"target v{target} fabricated a Pico calibration value for zone 1"
        )


def test_downgrade_v4_to_v1_drops_everything_v1_cannot_express_and_says_so():
    doc = _load("v4_synthesized.json")
    out, report = cfg_convert.convert(doc, 1)
    z0 = out["zones"][0]
    # v1's document SHAPE only requires index/pid_*/model_*/tc_type -- these
    # must be dropped going to v1.
    for key in ("name", "guard_wrong_dir_window_s", "fuzzy_strength_pct", "coupling_c0", "coupling_c1"):
        assert key not in z0
    # normal_current_a and the settings_source_g<N> family are additive-only
    # at every BACKUP_FORMAT_VERSION (never version-gated by firmware, see
    # backup_import.c's own "no BACKUP_FORMAT_VERSION bump" comments) so
    # they are NOT stripped just because the target is v1 -- only the
    # coupling-representation change and the v1/v2/v3 shape fields are.
    assert z0["normal_current_a"] == doc["zones"][0]["normal_current_a"]
    assert z0["settings_source_g0"] == doc["zones"][0]["settings_source_g0"]
    assert report.lossy
    dropped_fields = {o.field for o in report.outcomes if o.outcome == "dropped"}
    assert "name" in dropped_fields
    assert any(f.startswith("coupling_c") for f in dropped_fields)


def test_downgrade_v4_to_v3_collapses_coupling_row_to_single_neighbor_and_reports_loss():
    doc = _load("v4_synthesized.json")
    out, report = cfg_convert.convert(doc, 3)
    z0 = out["zones"][0]
    # zone 0's row was coupling_c1=0.12, coupling_c2=0.05 -- 0.12 has the
    # larger magnitude and must be the one kept.
    assert z0["coupling_neighbor_zone"] == 1
    assert z0["coupling_coeff"] == pytest.approx(0.12)
    assert "coupling_c1" not in z0 and "coupling_c2" not in z0
    dropped = [o for o in report.outcomes if o.outcome == "dropped" and o.field == "coupling_c2"]
    assert dropped, "the smaller-magnitude neighbor coefficient must be reported as dropped"


def test_upgrade_v3_to_v4_expands_single_neighbor_to_full_row_and_reports_derivation():
    doc = _load("v3_synthesized.json")
    out, report = cfg_convert.convert(doc, 4)
    z0 = out["zones"][0]
    assert z0["coupling_c1"] == pytest.approx(0.12)
    assert z0["coupling_c0"] == 0.0
    assert "coupling_coeff" not in z0 and "coupling_neighbor_zone" not in z0
    derived = [o for o in report.outcomes if o.outcome == "derived" and "coupling" in o.field]
    assert derived, "expanding a legacy single-neighbor pair into a full row must be reported as derived"


def test_round_trip_a_to_b_to_a_is_not_reported_as_lossless():
    """A round trip through an intermediate version is lossy in general --
    converting v4 -> v1 -> v4 must not silently claim the second hop
    restored everything the first hop dropped."""
    v4 = _load("v4_synthesized.json")
    v1, report_down = cfg_convert.convert(v4, 1)
    back_to_v4, report_up = cfg_convert.convert(v1, 4)
    assert report_down.lossy
    # The round trip did not restore what was dropped -- the two zone
    # objects must differ from the original.
    assert back_to_v4["zones"][0] != v4["zones"][0]
    assert "coupling_c1" not in back_to_v4["zones"][0]
    assert "name" not in back_to_v4["zones"][0]


def test_fetch_board_backup_version_uses_export_endpoint(monkeypatch):
    calls = []

    class _FakeResp:
        def __enter__(self):
            return self

        def __exit__(self, *a):
            return False

        def read(self):
            return json.dumps({"kind": "kilnctl_backup", "version": 2, "zones": [], "profiles": []}).encode()

    def _fake_urlopen(url, timeout=None):
        calls.append(url)
        return _FakeResp()

    monkeypatch.setattr(cfg_convert.urllib.request, "urlopen", _fake_urlopen)
    version = cfg_convert.fetch_board_backup_version("192.168.1.42")
    assert version == 2
    assert calls == ["http://192.168.1.42/api/backup/export"]


def test_cli_to_board_end_to_end(tmp_path, monkeypatch, capsys):
    def _fake_fetch(host, timeout_s=5.0):
        assert host == "192.168.1.42"
        return 1

    monkeypatch.setattr(cfg_convert, "fetch_board_backup_version", _fake_fetch)
    out_path = tmp_path / "out.json"
    rc = cfg_convert.main([
        str(FIXTURES / "v4_synthesized.json"),
        "--to-board", "192.168.1.42",
        "-o", str(out_path),
        "--quiet",
    ])
    assert rc == 0
    out_doc = json.loads(out_path.read_text(encoding="utf-8"))
    assert out_doc["version"] == 1
    assert "name" not in out_doc["zones"][0]


def test_real_capture_loads_and_has_no_calibration_or_credential_keys():
    """The real bench capture is exactly the kind of document
    _check_forbidden already guards against carrying credentials in --
    confirm here too, and confirm the bench's uncalibrated CT channels show
    up as the calibration keys being simply ABSENT, not zeroed or
    defaulted, matching this module's own never-fabricate contract."""
    doc = _load("v4_bench1_2026-09-16.json")
    assert doc["kind"] == "kilnctl_backup"
    assert doc["version"] == 4
    for zone in doc["zones"]:
        for key in cfg_convert.CALIBRATION_KEYS:
            assert key not in zone, f"real capture unexpectedly carries calibration key {key}"
        for key in zone:
            assert not cfg_convert.FORBIDDEN_KEY_RE.match(key)


def test_real_capture_downgrade_to_v3_collapses_multi_neighbor_coupling():
    """Unlike the synthesized v4 fixture (each zone has at most two nonzero
    coupling cells), the real bench capture's zones each have TWO nonzero
    neighbor coefficients (a genuine 3-zone coupling matrix) -- exercising
    the same v4->v3 collapse-to-strongest-neighbor path against real
    hardware-measured coupling data rather than hand-picked numbers."""
    doc = _load("v4_bench1_2026-09-16.json")
    out, report = cfg_convert.convert(doc, 3)
    z0 = out["zones"][0]
    # Real zone 0 row: coupling_c0=0.0, coupling_c1=25.4167, coupling_c2=24.5203
    # -- channel 1 has the larger magnitude and must be the one kept.
    assert z0["coupling_neighbor_zone"] == 1
    assert z0["coupling_coeff"] == pytest.approx(25.4167)
    assert "coupling_c1" not in z0 and "coupling_c2" not in z0
    dropped = [o for o in report.outcomes if o.outcome == "dropped" and o.field == "coupling_c2"]
    assert dropped, "the smaller-magnitude real neighbor coefficient must be reported as dropped"
    assert report.lossy


def test_real_capture_round_trips_at_same_version():
    doc = _load("v4_bench1_2026-09-16.json")
    out, report = cfg_convert.convert(doc, 4)
    assert out == doc
    assert not report.lossy


def test_cli_rejects_forbidden_document(tmp_path):
    bad = tmp_path / "bad.json"
    bad.write_text(json.dumps({
        "kind": "kilnctl_backup", "version": 4, "zones": [], "profiles": [],
        "kiln_auth": {"ssid": "x", "password": "y"},
    }))
    rc = cfg_convert.main([str(bad), "--to-version", "1", "--quiet"])
    assert rc == 1


def test_update_repo_passes_through_every_direction_and_value():
    """WP9: the top-level update_repo string is carried verbatim (including "" and a
    non-default repo), across upgrade, downgrade and same-version conversion, and its
    absence stays absent. It is never version-gated."""
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    for value in ("", "someone/fork", "budarriola/kilnCtl"):
        doc = dict(base)
        doc["update_repo"] = value
        for target in (1, 3, 4, int(doc["version"])):
            out, _report = cfg_convert.convert(doc, target)
            assert out["update_repo"] == value, (value, target)
    doc = dict(base)
    doc.pop("update_repo", None)
    for target in (1, 4):
        out, _report = cfg_convert.convert(doc, target)
        assert "update_repo" not in out


def test_top_level_timing_profiles_carried_and_device_local_keys_reported():
    doc = _load("v4_synthesized.json")
    doc = dict(doc)
    doc["timing_profiles"] = [{"name": "fast", "ramp_lock_band_c": 25.0}]
    doc["ct_map_informational_only"] = [{"zone": 0, "ct_channel": 1}]
    doc["kiln_configs"] = []
    out, report = cfg_convert.convert(doc, 4)
    assert out["timing_profiles"] == doc["timing_profiles"]
    assert "ct_map_informational_only" not in out and "kiln_configs" not in out
    dropped = {o.field for o in report.outcomes if o.outcome == "dropped"}
    assert {"ct_map_informational_only", "kiln_configs"} <= dropped
    assert report.lossy


def test_absent_top_level_keys_stay_absent():
    out, report = cfg_convert.convert(_load("v4_synthesized.json"), 4)
    assert "timing_profiles" not in out
    assert not any(o.field in ("timing_profiles", "kiln_configs") for o in report.outcomes)


def test_aux_outputs_passes_through_every_direction():
    """The top-level aux_outputs array is carried verbatim in every direction, and its
    absence stays absent (old firmware ignores the unknown key, new firmware omit-preserves)."""
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    aux = [{"relay": 3, "enabled": True, "tc_zone": 1, "hyst_c": 4.25, "min_on_s": 10, "min_off_s": 20}]
    doc = dict(base)
    doc["aux_outputs"] = aux
    for target in (1, 3, 4, int(doc["version"])):
        out, _report = cfg_convert.convert(doc, target)
        assert out["aux_outputs"] == aux, target
    doc = dict(base)
    doc.pop("aux_outputs", None)
    out, _report = cfg_convert.convert(doc, 4)
    assert "aux_outputs" not in out


def test_additive_top_level_prefs_pass_through():
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    extra = {"relay_cycles": {"hw_relays": 4, "c0": 1}, "unit": 1, "ramp_assist": True,
             "display_power": {"brightness_percent": 50}, "hidden_builtin_profiles": ["a"],
             "tz": "UTC0", "relay_names": [{"relay": 1, "name": "x", "type": 2}],
             "witness_offsets": [{"l": 4.5, "n": 2, "m": 305419896}, {"l": 0, "n": 0, "m": 0}, {"l": -3, "n": 1, "m": 4294967295}],
             "energy_rates": {"v": 1, "currency": "$", "note": "t", "default_price": 4372,
                              "entries": [{"months": 4095, "days": 127, "start_min": 0, "end_min": 1440, "price": 6150}],
                              "max_entries": 24, "price_unit": 0.0001}}
    doc = dict(base)
    doc.update(extra)
    for target in (1, 3, 4, int(doc["version"])):
        out, _report = cfg_convert.convert(doc, target)
        for k, v in extra.items():
            assert out[k] == v, (k, target)
    out, _report = cfg_convert.convert(dict(base), 4)
    assert not any(k in out for k in extra)


def test_topology_keys_kept_at_v7_dropped_below():
    doc = {"kind": "kilnctl_backup", "version": 7, "profiles": [], "zones": [],
           "thermo_count": 3, "relay_count": 4}
    out, _ = cfg_convert.convert(doc, 7)
    assert out["thermo_count"] == 3 and out["relay_count"] == 4
    out, report = cfg_convert.convert(doc, 6)
    assert "thermo_count" not in out and "relay_count" not in out
    assert any(o.field == "thermo_count" and o.outcome == "dropped" for o in report.outcomes)


def test_ramp_assist_stretch_max_pct_kept_and_validated():
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    for pct in (0, 100, 300):
        doc = dict(base, ramp_assist_stretch_max_pct=pct)
        for target in (1, 4, int(doc["version"])):
            out, _ = cfg_convert.convert(doc, target)
            assert out["ramp_assist_stretch_max_pct"] == pct, (pct, target)
    out, _ = cfg_convert.convert(dict(base), 4)
    assert "ramp_assist_stretch_max_pct" not in out  # older input: not fabricated
    for bad in (301, -1, "100", True, 1.5):
        with pytest.raises(cfg_convert.CfgConvertError):
            cfg_convert.convert(dict(base, ramp_assist_stretch_max_pct=bad), 4)


def test_kiln_volume_l_kept_unchanged_and_never_fabricated():
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    for liters in (0, 197.5, 5000):
        doc = dict(base, kiln_volume_l=liters)
        for target in (1, 4, int(doc["version"])):
            out, _ = cfg_convert.convert(doc, target)
            assert out["kiln_volume_l"] == liters, (liters, target)
    out, _ = cfg_convert.convert(dict(base), 4)
    assert "kiln_volume_l" not in out  # an older backup: no size is invented (the board keeps what it has)


def test_board_wide_settings_and_favourites_kept_and_never_fabricated():
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    extra = {
        "max_simultaneous_relays": 2,
        "continue_on_zone_trip": 1,
        "pc_link_abort_silence_ms": 12345.5,
        "favorite_profiles": [0, 3, 129],
    }
    doc = dict(base, **extra)
    for target in (1, 4, int(doc["version"])):
        out, _ = cfg_convert.convert(doc, target)
        for key, value in extra.items():
            assert out[key] == value, (key, target)
    out, _ = cfg_convert.convert(dict(base), 4)
    for key in extra:
        assert key not in out, key  # an older backup: nothing is invented, the board keeps its own values


def test_cooling_safe_open_dc_kept_unchanged_and_never_fabricated():
    base = json.loads((FIXTURES / "v1_synthesized.json").read_text(encoding="utf-8"))
    for tenths in (378, 933, 1489):
        doc = dict(base, cooling_safe_open_dc=tenths)
        for target in (1, 4, int(doc["version"])):
            out, _ = cfg_convert.convert(doc, target)
            assert out["cooling_safe_open_dc"] == tenths, (tenths, target)
    out, _ = cfg_convert.convert(dict(base), 4)
    assert "cooling_safe_open_dc" not in out  # an older backup: the board keeps its own setting


def test_relay_not_a_known_zone_key():
    assert "relay" not in cfg_convert.KNOWN_ADDITIVE_ZONE_KEYS


# --- AUDIT5 LOW-2: keep or clearly refuse what cannot be expressed; odd files give one plain line -----------------

def _v7_doc() -> dict:
    return {"kind": "kilnctl_backup", "version": 7, "zones": [], "profiles": [
        {"id": 0, "name": "p", "segments": [
            {"target_c": 100.0, "ramp_c_per_hr": 50.0, "dwell_min": 5, "seg_kind": 0},
            {"target_c": 0.0, "ramp_c_per_hr": 0.0, "dwell_min": 0, "seg_kind": 1, "io_target": 0, "io_state": 1}]}]}


def test_downgrade_below_v6_refuses_a_relay_on_off_segment():
    with pytest.raises(cfg_convert.CfgConvertError, match="relay on/off step"):
        cfg_convert.convert(_v7_doc(), 5)
    out, _ = cfg_convert.convert(_v7_doc(), 6)  # v6 can express it
    assert out["profiles"][0]["segments"][1]["seg_kind"] == 1


def test_downgrade_below_v6_keeps_plain_profiles():
    doc = _v7_doc()
    del doc["profiles"][0]["segments"][1]
    out, _ = cfg_convert.convert(doc, 5)
    assert len(out["profiles"][0]["segments"]) == 1


def test_target_newer_than_known_is_refused():
    with pytest.raises(cfg_convert.CfgConvertError, match="newer"):
        cfg_convert.convert(_v7_doc(), 99)


def test_zones_as_object_is_a_plain_error():
    doc = _v7_doc()
    doc["zones"] = {"0": {}}
    with pytest.raises(cfg_convert.CfgConvertError, match="list of objects"):
        cfg_convert.load_package(json.dumps(doc))


def test_cli_odd_files_give_one_error_line(tmp_path, capsys):
    good = json.dumps(_v7_doc())
    for name, data in (("bom.json", b"\xef\xbb\xbf" + good.encode()), ("u16.json", good.encode("utf-16"))):
        f = tmp_path / name
        f.write_bytes(data)
        assert cfg_convert.main([str(f), "--to-version", "7", "--quiet"]) == 0  # readable, not a traceback
    capsys.readouterr()
    f = tmp_path / "bin.json"
    f.write_bytes(b"\xff\xfe\x00")
    assert cfg_convert.main([str(f), "--to-version", "7"]) == 1
    f2 = tmp_path / "zones.json"
    d = _v7_doc()
    d["zones"] = {"a": 1}
    f2.write_text(json.dumps(d))
    assert cfg_convert.main([str(f2), "--to-version", "7"]) == 1
    assert cfg_convert.main([str(tmp_path / "missing.json"), "--to-version", "7"]) == 1
    err = capsys.readouterr().err
    assert "Traceback" not in err and err.count("cfg_convert: error:") == 3

