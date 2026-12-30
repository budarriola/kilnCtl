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
    # WEBUNIT: these texts end on the web through the one JSON escaper (kiln_json_escape_ctl renders the marker in the
    # user's unit), on the LCD through ui_page_home_refresh (autotune end line), in stored records with the marker, and
    # in the logs and on the PC link without it (unit_text_strip_markers), plain Celsius.
    "control/thermal_guard.c",                 # guard detail -> executor fault_reason, autotune msg, run_state last run
    "control/autotune_engine_allzones_relay.c",  # relay-test stop texts -> autotune status JSON, LCD end line
    "persist/kiln_cfg_store.c",                # ceiling refusals -> kiln_cfg_http JSON, backup restore plain text
    # WEBUNIT-2: range texts in words and in the user's unit; each exit renders (or strips) the marker.
    "http/live_edit_apply.c",                  # LCD "Refused:" line renders (ui_page_edit_firing), web JSON escaper
    "http/zones_http_post_parse.c",            # zone field refusal -> zones_http_post.c renders before httpd_resp_send_err
    "http/zones_http_post.c",                  # zones_post_send_refusal(): the renderer (marker only named in a comment)
    "http/backup_import.c",                    # restore refusals: backup_import_refusal_in_user_unit renders on the restore page
}
CAUSE_CALLERS_THAT_RENDER = {
    "ui/ui_page_diagnostics.c",
    "ui/ui_page_safety.c",
    "http/dashboard_status_http.c",
}
# JSON escapers in http/ that do NOT delegate to kiln_json_escape_ctl: each carries only operator notes or texts
# without temperatures. A new one must be added here with the reason, or delegate.
OWN_ESCAPERS_WITHOUT_TEMPS = {
    "http/setup_progress_http.c",     # skip notes typed by the operator
    "http/ct_guided_cal_common.c",    # CT guided-calibration texts, no temperatures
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


def _read(rel):
    return (DRIVERS / rel).read_text(encoding="utf-8", errors="replace")


def test_web_exit_renders_and_machine_exits_stay_celsius():
    esc = _read("common/json_escape_ctl.h")
    assert "kiln_json_fahrenheit" in esc and "kiln_json_escape_ctl_plain" in esc
    up = _read("persist/unit_pref.c")
    assigns = len(re.findall(r"^\s+s_unit_pref = ", up, re.M))
    assert assigns >= 4 and len(re.findall(r"^\s+kiln_json_fahrenheit = ", up, re.M)) == assigns, \
        "every write of the unit preference in unit_pref.c must also set the web exit's unit flag"
    assert "kiln_json_escape_ctl_plain(" in _read("http/backup_export.c"), "an export is stored data: plain Celsius"
    assert "kiln_json_escape_ctl(" in _read("http/profiles_http_internal.h"), "profiles routes must share the one escaper"


def test_http_escapers_all_render_or_are_listed():
    own = set()
    for rel, txt in _sources():
        if not rel.startswith("http/") or not rel.endswith((".c", ".h")):
            continue
        for m in re.finditer(r"\b\w*json_escape\w*\s*\([^;{)]*\)\s*\{", txt):
            body = txt[m.end(): m.end() + 900]
            body = body[: body.find("\n}\n")] if "\n}\n" in body else body
            if "kiln_json_escape_ctl" not in body:
                own.add(rel)
    # nvs_keys_json_escape delegates; backup_import writes its own warning loop (marker bytes become blanks there)
    own -= {"http/diagnostics_http.c"}
    assert own <= OWN_ESCAPERS_WITHOUT_TEMPS, f"new JSON escaper that does not render unit markers: {sorted(own - OWN_ESCAPERS_WITHOUT_TEMPS)}"


def test_zone_refusals_never_leave_raw():
    txt = _read("http/zones_http_post.c")
    assert not re.search(r"httpd_resp_send_err\([^;]*\berr_reason\b", txt), "a parse refusal may be marked: zones_post_send_refusal()"
    assert txt.count("zones_post_send_refusal(req, err_reason)") == 2
    # the renderer's scratch is 96 B: every marked literal must fit it, one character spare for the F number
    for lit in re.findall(r'\*err_reason\s*=\s*([^;]*UT_(?:ABS|DELTA)[^;]*);', _read("http/zones_http_post_parse.c")):
        assert sum(len(q) for q in re.findall(r'"([^"]*)"', lit)) + 4 < 96, lit


def test_lcd_exits_render_marked_texts():
    assert "unit_text_render_inplace(fs_buf" in _read("ui/ui_page_home_refresh.c"), "end notice line (LCD) must render markers"
    ef = _read("ui/ui_page_edit_firing.c")
    assert ef.count("unit_text_render_inplace(msg") >= 2, "both live-edit refusal exits on the LCD must render markers"


# New user-visible text with a plain Celsius number in the covered producers fails here: write "%.1f" UT_ABS (a reading,
# a limit) or "%.1f" UT_DELTA (a difference, a rate) instead, so the web and LCD show the user's unit.
PLAIN_C_PRODUCERS = (
    "control/thermal_guard.c",
    "control/autotune_engine_allzones_relay.c",
    "persist/kiln_cfg_store.c",
)
PLAIN_C_PATTERN = re.compile(r"%[-+ 0-9.]*l?[fgd]\s?C(?![A-Za-z_])")


def test_covered_producers_have_no_plain_celsius_numbers():
    bad = []
    for rel in PLAIN_C_PRODUCERS:
        for n, line in enumerate(_read(rel).splitlines(), 1):
            code = line.split("//")[0]
            if code.lstrip().startswith(("*", "/*")) or "ESP_LOG" in code:
                continue
            for q in re.findall(r'"((?:[^"\\]|\\.)*)"', code):
                if PLAIN_C_PATTERN.search(q):
                    bad.append(f"{rel}:{n}: {q[:80]}")
    assert not bad, "plain Celsius number in a user-visible text (use UT_ABS / UT_DELTA):\n" + "\n".join(bad)
