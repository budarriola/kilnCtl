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
