"""The ownerkiln rows driver decodes result flags with the firmware's own name tables (parsed from the sources, never a hand copy)."""
import importlib.util
import os
import re

REPO = os.path.abspath(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", ".."))
DRV = os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "ownerkiln_rows.py")
spec = importlib.util.spec_from_file_location("ownerkiln_rows", DRV)
rows = importlib.util.module_from_spec(spec)
spec.loader.exec_module(rows)

HDR = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "control", "autotune_engine.h")
HTTP = os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", "http", "dashboard_autotune_http.c")


def _c_table(name):
    c = open(HTTP, encoding="utf-8", errors="replace").read()
    body = re.search(r"%s\[\]\s*=\s*\{(.*?)\n\};" % name, c, re.S).group(1)
    return re.findall(r"\{(AUTOTUNE_AZ_\w+),\s*\"(\w+)\"\}", body)


def test_run_and_result_tables_equal_the_firmware_tables():
    defs = {n: int(v, 16) for n, v in re.findall(r"#define\s+(AUTOTUNE_AZ_(?:FLAG|RF)_\w+)\s+(0x[0-9A-Fa-f]+)u", open(HDR, encoding="utf-8", errors="replace").read())}
    for tab, mine in (("k_az_flag_names", rows.AZ_FLAGS), ("k_az_res_flag_names", rows.RF_FLAGS)):
        want = {defs[m]: n for m, n in _c_table(tab)}
        assert mine == want and len(want) >= 20
    # every run flag bit of the header has a name in the JSON table (a new flag the status page cannot name would be decoded as unnamed)
    named = set(rows.AZ_FLAGS) | set(rows.RF_FLAGS)
    assert {v for k, v in defs.items() if k.startswith("AUTOTUNE_AZ_FLAG_")} <= set(rows.AZ_FLAGS)
    assert {v for k, v in defs.items() if k.startswith("AUTOTUNE_AZ_RF_")} <= set(rows.RF_FLAGS)
    assert named


def test_decode_uses_the_right_table_per_kind():
    assert rows.decode(0x4000, rows.AZ_FLAGS) == "reach_stop"          # run flag REACH_STOP
    assert rows.decode(0x4000, rows.RF_FLAGS) == "operator_stop"       # the same bit means something else in a result's flags
    assert rows.decode(0x20, rows.RF_FLAGS) == "gains_out_of_bounds"
    assert rows.decode(0x20, rows.AZ_FLAGS) == "cp_estimate"
    assert rows.decode(0, rows.AZ_FLAGS) == "none"


def test_one_zone_variant_is_refused():
    import sys
    import pytest
    old = sys.argv
    sys.argv = ["ownerkiln_rows.py", "x", "--out", "x", "--bracket", "nom", "--zones", "1"]
    try:
        with pytest.raises(SystemExit) as e:
            rows.main()
    finally:
        sys.argv = old
    assert "ONEZ-PLANT" in str(e.value) and "no valid one-zone" in str(e.value)


def test_loader_fails_loudly_on_a_mask_without_a_name(tmp_path):
    import shutil
    import pytest
    for rel in (("control", "autotune_engine.h"), ("http", "dashboard_autotune_http.c")):
        d = tmp_path / "firmware" / "KilnFW" / "App" / "drivers" / rel[0]
        d.mkdir(parents=True, exist_ok=True)
        shutil.copy(os.path.join(REPO, "firmware", "KilnFW", "App", "drivers", *rel), d / rel[1])
    hdr = tmp_path / "firmware" / "KilnFW" / "App" / "drivers" / "control" / "autotune_engine.h"
    hdr.write_text(hdr.read_text(encoding="utf-8", errors="replace") + "\n#define AUTOTUNE_AZ_FLAG_NEWTHING 0x8000000u\n", encoding="utf-8")
    with pytest.raises(RuntimeError, match="NEWTHING"):
        rows.load_flag_tables(str(tmp_path))


def test_trip_line_format_keeps_the_run_fault_pattern_and_the_bracket_at_the_end():
    src = open(os.path.join(REPO, "firmware", "KilnFW", "App", "test", "sim_realexec.c"), encoding="utf-8", errors="replace").read()
    line = [l for l in src.splitlines() if l.startswith('        printf("TRIP %s t=')][0]
    assert '%s%s: %s [true sensor node %.0f %.0f %.0f C]\\n"' in line
    out = open(os.path.join(REPO, "docs", "sim", "data", "ownerkiln", "rows_r6", "fire_high_ctoff.txt"), encoding="utf-8").read()
    assert "true sensor node then 1098 1093 1079 C" in rows.firing_row(out)
    sample = "TRIP row t=48327 s (13.424 h) zone 0 guard 1 (heating failed) RUN-FAULT: rose 2.25 C [true sensor node 1093 1089 1075 C]"
    assert re.search(r".*?RUN-FAULT: (.*)$", sample).group(1).startswith("rose 2.25 C")
