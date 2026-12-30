"""The PC tools keep two copies of the Pico slot size; the one shared value is
KILNLINK_UPDATE_SLOT_SIZE in firmware/CommonFW/include/kilnlink/kilnlink_update.h.
A change on one side only fails here."""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HEADER = ROOT / "firmware" / "CommonFW" / "include" / "kilnlink" / "kilnlink_update.h"
SRC = ROOT / "tools" / "PcTools" / "src" / "kilnctrl"


def _header_value(name: str) -> int:
    m = re.search(r"#define\s+" + name + r"\s+(0x[0-9A-Fa-f]+|\d+)u?\b", HEADER.read_text())
    assert m, name
    return int(m.group(1), 0)


def _py_value(fname: str, var: str) -> int:
    m = re.search(r"^" + var + r"\s*=\s*(0x[0-9A-Fa-f]+|\d+)", (SRC / fname).read_text(), re.M)
    assert m, (fname, var)
    return int(m.group(1), 0)


def test_pico_slot_size_matches_header():
    want = _header_value("KILNLINK_UPDATE_SLOT_SIZE")
    assert _py_value("pico_two_slot.py", "SLOT_SIZE") == want
    assert _py_value("mcp_server_recovery.py", "MAX_PICO_IMAGE_BYTES") == want


def test_pico_slot_bases_match_header():
    xip = _header_value("KILNLINK_UPDATE_XIP_BASE")
    assert _py_value("pico_two_slot.py", "SLOT_A_BASE") == xip + _header_value("KILNLINK_UPDATE_SLOT_A_OFFSET")
    assert _py_value("pico_two_slot.py", "SLOT_B_BASE") == xip + _header_value("KILNLINK_UPDATE_SLOT_B_OFFSET")
