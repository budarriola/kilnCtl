"""AUDIT5 LOW-1 exit rule: a unit marker (UT_ABS / UT_DELTA, unit_text.h) may only exist in a text whose every exit
is accounted for. Today that is the trip cause (rendered at the LCD and the dashboard status route; JSON escapers
drop the marker) and the live-edit refusal (rendered on the LCD, stripped for the log and JSON).

A new file that writes markers, or a new caller of the numbered trip cause that does not render it, fails here:
add the exit's render/strip first, then extend the lists with the reason."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[3]
DRIVERS = ROOT / "firmware" / "KilnFW" / "App" / "drivers"

MARKER_WRITERS = {
    "common/unit_text.h",
    "safety/safety_trip_words.h",    # trip cause: exits ui_page_diagnostics, ui_page_safety, dashboard_status_http
    "control/profile_executor.c",    # live-edit refusal: LCD renders, log + JSON strip
}
CAUSE_CALLERS_THAT_RENDER = {
    "ui/ui_page_diagnostics.c",
    "ui/ui_page_safety.c",
    "http/dashboard_status_http.c",
}


def _sources():
    for p in DRIVERS.rglob("*"):
        if p.suffix in (".c", ".h") and p.is_file():
            yield p.relative_to(DRIVERS).as_posix(), p.read_text(encoding="utf-8", errors="replace")


def test_only_known_files_write_unit_markers():
    found = {rel for rel, txt in _sources() if re.search(r"\bUT_(ABS|DELTA)\b", txt)}
    assert found == MARKER_WRITERS, f"marker writers changed: {sorted(found ^ MARKER_WRITERS)}"


def test_every_numbered_cause_caller_renders_it():
    callers = {rel for rel, txt in _sources()
               if rel.endswith(".c") and re.search(r"safety_trip_words_cause_numbered\s*\(", txt)}
    assert callers == CAUSE_CALLERS_THAT_RENDER, f"new or missing cause caller: {sorted(callers ^ CAUSE_CALLERS_THAT_RENDER)}"
    for rel in callers:
        txt = (DRIVERS / rel).read_text(encoding="utf-8", errors="replace")
        assert "unit_text_render_inplace" in txt, f"{rel} shows the trip cause without rendering the unit markers"


def test_log_of_refusal_is_stripped_and_json_escapers_drop_markers():
    pe = (DRIVERS / "control/profile_executor.c").read_text(encoding="utf-8", errors="replace")
    assert re.search(r"unit_text_render_inplace\(err_msg, sizeof\(err_msg\), false\);\s*[^\n]*\n\s*ESP_LOGW\(PE_TAG, \"live profile edit NOT adopted", pe)
    for rel in ("common/json_escape_ctl.h", "http/profiles_http_internal.h"):
        assert "kiln_json_unit_marker_at" in (DRIVERS / rel).read_text(encoding="utf-8", errors="replace")
