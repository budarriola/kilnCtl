"""WIZ-A1: the thermocouple range table exists in three places and must be one table.

The safety processor's page (safety_commissioning_page.html, TC_MAX_C_BY_TYPE) is the reference. The board's zones POST
(zones_config_json.h, zone_tc_type_max_c) refuses a zone maximum above it, and the setup wizard (commissioning_shared.js, added
by WIZ-A2) must use the same numbers. A type K limit of 1350 C in one place and 1372 C in another would refuse the real kiln's
stored 1355 C.
"""
import re
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
HTTP = ROOT / "firmware" / "KilnFW" / "App" / "drivers" / "http"
PERSIST = ROOT / "firmware" / "KilnFW" / "App" / "drivers" / "persist"


def _js_table() -> dict[int, float]:
    text = (HTTP / "commissioning_shared.js").read_text(encoding="utf-8")
    m = re.search(r"global\.kcTcMaxC = \{(.*?)\};", text, re.S)
    assert m, "kcTcMaxC not found in commissioning_shared.js"
    return {int(k): float(v) for k, v in re.findall(r"(\d+):\s*([\d.]+)\s*,", m.group(1))}


def _c_table() -> list[float]:
    text = (PERSIST / "zones_config_json.h").read_text(encoding="utf-8")
    m = re.search(r"k_max_c\[8\]\s*=\s*\{(.*?)\};", text, re.S)
    assert m, "k_max_c[8] not found in zones_config_json.h"
    return [float(v) for v in re.findall(r"([\d.]+)f", m.group(1))]


def _page_type_k_max(name: str) -> float:
    text = (HTTP / name).read_text(encoding="utf-8")
    m = re.search(r"name: 'Type K', min: -?\d+, max: (\d+)", text)
    assert m, "Type K row not found in " + name
    return float(m.group(1))


def test_c_table_equals_the_shared_js_table():
    js = _js_table()
    c = _c_table()
    assert sorted(js) == list(range(8))
    assert c == [js[i] for i in range(8)]


def test_type_k_ends_at_1372_not_1350():
    assert _js_table()[3] == 1372.0
    assert _c_table()[3] == 1372.0


def test_the_pages_show_the_same_type_k_end():
    assert _page_type_k_max("setup_wizard_page.html") == 1372.0
    assert _page_type_k_max("zones_page.html") == 1372.0


def test_the_safety_page_keeps_no_table_of_its_own():
    text = (HTTP / "safety_commissioning_page.html").read_text(encoding="utf-8")
    assert "var TC_MAX_C_BY_TYPE" not in text
