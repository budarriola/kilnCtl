#!/usr/bin/env python3
"""cfg_convert.py -- host-side, arbitrary-direction converter for the kiln
configuration "backup package" (the JSON document GET /api/backup/export
produces and POST /api/backup/import accepts -- see
firmware/KilnFW/App/drivers/http/backup_export.c/backup_import.c/
backup_http_internal.h).

WHY THIS EXISTS (see docs/CONFIG_MIGRATION_CHAIN.md and CLAUDE.md's
pointer to it): the board's own firmware is deliberately kept to one
migration step -- N-1 to N -- so a board more than one release behind cannot
read its own on-flash config and falls back to firmware defaults, silently
losing tuning. This tool moves the *arbitrary* version-to-version conversion
burden onto the PC, where it is cheap, while leaving the board's on-flash
migration code untouched. This module never runs on the board and never
changes firmware migration behaviour.

SCOPE. The document this module converts is the BACKUP document -- the
top-level "version" field is BACKUP_FORMAT_VERSION (currently 7, see
backup_http_internal.h), not ZONES_CFG_VERSION (the on-flash per-zone schema
version, currently 27). The two are different numbers for a reason: most of
the fields ZONES_CFG_VERSION bumps added to the on-flash struct were folded
into the backup document as purely-additive, presence-gated optional keys
with NO BACKUP_FORMAT_VERSION bump at all (backup_import.c's own comments say
so at each one: "No BACKUP_FORMAT_VERSION bump -- these are purely additive
optional keys"). backup_import.c already treats the whole document as a
MERGE onto whatever the target board currently has: a key that is absent
leaves the corresponding on-board value untouched. That means the only
places where BACKUP_FORMAT_VERSION genuinely changes the document's SHAPE
(not just which optional keys might be present) are:

  - v1 -> v2 (2026-08-21): a zone entry grew from {pid_kp/ki/kd, model_*,
    tc_type} to also unconditionally carrying name/relay_mask/thermo_mask/
    ct_mask/cal_offset_c/max_ramp_c_per_hr/sanity_rate_c_per_min/
    control_mode/max_temp_c/min_temp_c/heater_*/guard_*/
    cross_zone_max_delta_c/settings_source.
  - v2 -> v3 (2026-08-30): fuzzy_strength_pct added, and zone-to-zone
    coupling first appears, expressed as at most ONE neighbor per zone via
    the coupling_coeff/coupling_neighbor_zone pair.
  - v3 -> v4 (2026-08-30, same-day follow-up): coupling_coeff/
    coupling_neighbor_zone is replaced by one coupling_c<N> key per neighbor
    channel (a full row, not just one pair) -- this is the one genuinely
    LOSSY shape change in the format's history, because a v3-or-earlier
    document can only ever have expressed one neighbor.

Every other field this module knows about (coupling_tau_c<N>,
coupling_dead_time_c<N>, coupling_diag_k_dc, settings_source_g<N>,
ease_off_window_mult, approach_rate_cap_c_per_hr, error_band_c,
rate_band_c_per_s, relay_type, progress_band_c, zone_type,
model_fit_temp_c/ambient_c, coil_power_w, autotune_baseline_k_dc,
adaptive_tune_enabled, tuning_*, normal_current_a) is additive-only in every
BACKUP_FORMAT_VERSION from 1 through the current one: presence, not the
version number, decides whether it is carried. This module follows that same
presence-first rule -- exactly as backup_import.c does -- rather than
inventing a second, parallel notion of "what version introduced this key"
that the firmware does not itself enforce.

DRIFT CONTROL (see the docstring class comment repeated in every
*_mirror_drift_check.py this repo already has -- CLAUDE.md's "Prioritize
mirror-drift checks" precedent, e.g. approach_rate_cap_mirror_drift_check.py):
this module owns a second copy of firmware's field vocabulary and version
constants, which is exactly the shape that has drifted silently before in
this codebase. Rather than trust hand maintenance,
firmware/KilnFW/App/test/cfg_convert_field_mirror_drift_check.py extracts the
live field list and version constants straight out of backup_export.c/
backup_import.c/backup_http_internal.h by regex and fails the build the
moment this module's KNOWN_ZONE_FIELDS/BACKUP_FORMAT_VERSION*/
LEGACY_COUPLING_KEYS disagree with what firmware actually emits or reads.
Run it directly, or let tools/run_all_checks.ps1 pick it up (it globs
check_*.ps1 recursively; see check_cfg_convert_field_mirror_drift.ps1).

NEVER FABRICATE A CALIBRATION VALUE. normal_current_a (ESP zones) and
i_normal_a (the Pico safety-side name for the same concept, per CLAUDE.md)
are never synthesized, defaulted, derived, or carried forward from a
different zone/channel by this module. If the source document does not have
the key, the output document does not either, and the report says so
explicitly under "dropped (calibration, never fabricated)". This is the
single property covered by its own regression test
(test_cfg_convert.py::test_never_fabricates_calibration).

NEVER EMIT A CREDENTIAL. This module refuses (raises CfgConvertError) if the
input document contains a "kiln_auth" key, or any key matching
FORBIDDEN_KEY_RE (ssid/password/psk/wifi-credential-shaped names) anywhere in
the document -- the real backup format never includes these (see
backup_http.h's header comment, cited above in backup_export.c), so their
presence means this is not a genuine board export and should not be trusted
silently. This module also never writes such a key to any output path.
"""
from __future__ import annotations

import argparse
import copy
import json
import re
import sys
import urllib.error
import urllib.request

from . import http_auth
from dataclasses import dataclass, field
from typing import Any, Optional

# ---------------------------------------------------------------------------
# Constants mirrored from backup_http_internal.h. Kept as plain module
# constants (not re-derived at import time) so this module has zero
# dependency on the firmware tree being checked out at all -- the mirror
# drift check (see module docstring) is what keeps them honest, not an
# import-time reach into firmware/.
# ---------------------------------------------------------------------------
BACKUP_FORMAT_VERSION = 7
BACKUP_FORMAT_VERSION_MIN = 1

# Every zone-level key this module knows firmware can emit/read today, by the
# BACKUP_FORMAT_VERSION at which the *document shape* first requires it
# (i.e. becomes unconditionally emitted rather than merely allowed to be
# absent). Keys not listed here at all are additive-only across every known
# version -- see module docstring -- and are simply carried through whenever
# present, at any target version.
V1_ZONE_KEYS = frozenset({"index", "pid_kp", "pid_ki", "pid_kd"})
# have_model / have_tc: optional even at v1.
V1_OPTIONAL_ZONE_KEYS = frozenset({"model_k_dc", "model_tau_s", "model_dead_time_s", "tc_type"})
V2_ZONE_KEYS = frozenset({
    "name", "relay_mask", "thermo_mask", "ct_mask", "cal_offset_c", "max_ramp_c_per_hr",
    "sanity_rate_c_per_min", "control_mode", "max_temp_c", "min_temp_c", "heater_window_ms",
    "heater_min_on_ms", "heater_min_off_ms", "guard_wrong_dir_window_s",
    "guard_wrong_dir_rate_c_per_min", "guard_off_settle_s", "guard_runaway_rate_c_per_min",
    "guard_runaway_margin_c", "guard_drift_period_s", "guard_sensor_fault_debounce_ticks",
    "guard_frozen_window_s", "cross_zone_max_delta_c", "settings_source",
})
V3_ZONE_KEYS = frozenset({"fuzzy_strength_pct"})
# The v3-only single-neighbor coupling representation; superseded (not
# removed -- backup_import.c still accepts it from an old document) at v4.
LEGACY_COUPLING_KEYS = frozenset({"coupling_coeff", "coupling_neighbor_zone"})
# The v4 full-row coupling representation. coupling_c<N> for N in
# range(num_channels) is generated, not listed literally, by
# _coupling_cell_key() below.
V4_COUPLING_KEY_PREFIX = "coupling_c"

# Additive-only keys (any version, any presence) that a future backup could
# carry. Listed so the mirror-drift check can confirm this module has not
# fallen behind a NEW additive key firmware started emitting, even though
# missing one is not a version-shape defect (a converter that has never
# heard of a brand-new additive key still round-trips every OTHER key
# correctly -- it just cannot explain that one key's fate, which is exactly
# what the mirror-drift check is for).
# "witness_offsets": [{"l", "n", "m"}] -- learned cone offsets; "m" is the zone-meaning stamp (firmware keeps an
# offset on restore only where it equals the restored zone's stamp; absent "m" = cleared). Carried verbatim.
# "tc_suspect": [{"s", "m"}] -- decision 70 suspect-thermocouple latch (s 0 none / 1 warn / 2 blocks the next start), same stamp rule.
ADDITIVE_TOP_LEVEL_KEYS = ("relay_cycles", "unit", "ramp_assist", "display_power",
                           "hidden_builtin_profiles", "tz", "relay_names", "stale_or_unknown_stores",
                           "ramp_assist_stretch_max_pct", "witness_offsets", "tc_suspect", "kiln_volume_l",
                           # COOLING (2026-12-26): the safe opening temperature, tenths of a degree C, carried verbatim.
                           "cooling_safe_open_dc",
                           # TIMELIMIT (2026-12-31): the longest firing, whole hours 1..168, carried verbatim.
                           "firing_limit_h",
                           # ROADMAP COST r1: the electricity rate schedule object (GET /api/rates shape), carried verbatim.
                           "energy_rates",
                           # BACKUP-GAPS F2/F6: board-wide zone-page settings and favourite profiles, carried verbatim; an older
                           # backup lacks them and the board then keeps its present values (never written as 0).
                           "max_simultaneous_relays", "continue_on_zone_trip", "pc_link_abort_silence_ms", "favorite_profiles")

# ELEMENT_AGING C2 (firmware d77dd32d3): ramp-assist stretch cap in percent, firmware range 0..300
# (RAMP_ASSIST_STRETCH_MAX_PCT_LIMIT), firmware default 100. Top-level, additive, absent in older
# backups (firmware then keeps its own default, so it is never fabricated here).
RAMP_ASSIST_STRETCH_MAX_PCT_LIMIT = 300

KNOWN_ADDITIVE_ZONE_KEYS = frozenset({
    "coupling_tau_c", "coupling_dead_time_c", "coupling_diag_k_dc", "settings_source_g",
    "ease_off_window_mult", "approach_rate_cap_c_per_hr", "error_band_c", "rate_band_c_per_s",
    "relay_type", "progress_band_c", "zone_type", "model_fit_temp_c", "model_fit_ambient_c",
    "coil_power_w", "autotune_baseline_k_dc", "tc_sheath_tau_s", "model_source", "loss_source", "loss_alpha", "loss_beta",
    "loss_t_amb_c", "loss_t_lo_c", "loss_t_hi_c", "adaptive_tune_enabled", "tuning_valid",
    "tuning_method", "tuning_rule", "tuning_settled", "tuning_extrapolation_converged",
    "tuning_tau_consistent", "tuning_baseline_c", "tuning_step_ambient_c", "tuning_raw_rise_c",
    "tuning_rise_inf_c", "normal_current_a", "safety_i_normal_a",
    # 2026-09-16 backup-round-trip-gap closure, group 1/2: ordinary
    # per-zone scalars, same shape as ease_off_window_mult etc. above.
    "failsafe_state", "hyst_c", "min_on_s", "min_off_s",
    # 2026-12-21 wizsize: the TOP-LEVEL kiln inside volume in liters (ADDITIVE_TOP_LEVEL_KEYS carries it); listed here only because the
    # mirror-drift check's extraction does not tell a zone key from a top-level key in the same file.
    "kiln_volume_l",
    # COOLING (2026-12-26): top-level as well, listed here for the same reason.
    "cooling_safe_open_dc", "firing_limit_h",
    # Group 3: a zone's index into the top-level timing_profiles[] bundle,
    # and the bundle's own per-entry field vocabulary (the mirror-drift
    # check's extraction regex does not distinguish a per-zone key from a
    # key inside a different top-level array in the same file, so the
    # bundle's field names have to be listed here too even though they are
    # not literally zone keys).
    "timing_profile", "timing_profiles", "progress_duty_min", "progress_window_s",
    "drift_hysteresis_c", "frozen_eps_c", "cross_zone_period_s", "bangbang_hysteresis_c",
    "cooling_limited_margin_c", "cooling_limited_hold_s", "ramp_lock_band_c",
    # Group 4 (export-only, deliberately never restored -- see
    # backup_export.c's own comment on the CT-channel-to-different-board
    # wiring hazard): the informational CT map/gain arrays and their
    # per-entry field names.
    "ct_map_informational_only", "k_ct_v_per_a_informational_only", "zone", "ct_channel",
    "k_v_per_a",
    # Profile segment/rule vocabulary now in backup profiles[] (additive, no version bump; the
    # drift check cannot tell a profiles[] key from a zone key). Absent on older backups.
    "seg_kind", "io_target", "io_state", "io_blocking", "io_leave_on_at_end", "on_off_rules",
    "segment", "enable", "phase_mask", "direction_mask", "temp_source", "temp_cmp", "temp_c",
    "time_start_s", "time_stop_s", "invert",
    # BACKUP_FORMAT_VERSION 5 (task 9, KILN_PROFILES_PLAN.md item 17
    # follow-up): the top-level kiln_configs[] array and its per-entry
    # fields -- like the CT-map group above, cfg_convert.py deliberately
    # never restores this array (kiln_cfg_store slots are a device-local
    # concept the converter has no business fabricating or cross-board
    # transplanting), so these are listed here purely so the mirror-drift
    # check can confirm this module has not simply never heard of them.
    "kiln_configs", "is_active", "package", "omitted",
    # BACKUP_FORMAT_VERSION 7 board topology. Handled at top level by the
    # v7 block in convert() (not per zone); listed here only because the
    # mirror-drift check's extraction regex sees them as emitted keys.
    "thermo_count", "relay_count",
    # ELEMENT_AGING C2 top-level int 0..300 (see RAMP_ASSIST_STRETCH_MAX_PCT_LIMIT).
    "ramp_assist_stretch_max_pct",
    # BACKUP-GAPS F2/F6: top-level (see ADDITIVE_TOP_LEVEL_KEYS).
    "max_simultaneous_relays", "continue_on_zone_trip", "pc_link_abort_silence_ms", "favorite_profiles",
})

# Calibration fields this module will NEVER fabricate, default, or derive.
# normal_current_a is the ESP-side name from backup_export.c. i_normal_a is
# the Pico/SaftyFW-side name for the analogous CT-normal concept (CLAUDE.md)
# -- not present under that bare name in today's ESP backup document, but
# guarded here too in case a future document folds safety-side config into
# the same package under that name. safety_i_normal_a is the actual key the
# backup document uses today (added 2026-09-16, "close the Pico's own
# i_normal_a gap") for the Pico's own S14/S15 arming baseline
# (zones_get_safety_pico_i_normal_a() in backup_export.c) -- it is the same
# never-fabricate hazard under a different document key, so it gets the same
# treatment as normal_current_a.
CALIBRATION_KEYS = frozenset({"normal_current_a", "i_normal_a", "safety_i_normal_a"})

# A document containing any of these has no business being processed by this
# tool at all -- see backup_http.h's own header comment: Wi-Fi credentials
# are never in the real export. kiln_auth is the NVS namespace CLAUDE.md
# names as never to be read.
FORBIDDEN_KEY_RE = re.compile(r"(?i)^(kiln_auth|ssid|password|psk|wifi_ssid|wifi_password)$")

DEFAULT_HTTP_TIMEOUT_S = 5.0


class CfgConvertError(RuntimeError):
    """Raised for a malformed/unsupported document, a forbidden key, or a
    board-communication failure when --to-board is used."""


@dataclass
class FieldOutcome:
    """One line of the conversion report: what happened to one field of one
    zone (or the top-level document)."""
    scope: str          # e.g. "zone 2" or "profile 0" or "document"
    field: str
    outcome: str        # "kept", "dropped", "derived", "defaulted"
    detail: str = ""

    def line(self) -> str:
        return f"{self.scope}: {self.field}: {self.outcome}" + (f" ({self.detail})" if self.detail else "")


@dataclass
class ConversionReport:
    source_version: int
    target_version: int
    outcomes: list = field(default_factory=list)

    def add(self, scope: str, field_name: str, outcome: str, detail: str = "") -> None:
        self.outcomes.append(FieldOutcome(scope, field_name, outcome, detail))

    @property
    def lossy(self) -> bool:
        return any(o.outcome == "dropped" for o in self.outcomes)

    def text(self) -> str:
        lines = [
            f"cfg_convert report: v{self.source_version} -> v{self.target_version}"
            + (" (LOSSY)" if self.lossy else " (lossless)"),
        ]
        for o in self.outcomes:
            lines.append("  " + o.line())
        if not self.outcomes:
            lines.append("  (no field required special handling; every present key carried through unchanged)")
        return "\n".join(lines)

    def to_dict(self) -> dict:
        return {
            "source_version": self.source_version,
            "target_version": self.target_version,
            "lossy": self.lossy,
            "outcomes": [
                {"scope": o.scope, "field": o.field, "outcome": o.outcome, "detail": o.detail}
                for o in self.outcomes
            ],
        }


def _coupling_cell_key(n: int) -> str:
    return f"{V4_COUPLING_KEY_PREFIX}{n}"


def _is_coupling_cell_key(k: str) -> bool:
    """True only for coupling_c<digits> (coupling_c0, coupling_c12, ...) --
    NOT coupling_coeff, which shares the same string prefix but is the
    legacy single-neighbor key, not a per-cell one. A plain startswith()
    check here would delete coupling_coeff right after this module had just
    written it (found by test_downgrade_v4_to_v3_collapses_coupling_row_
    to_single_neighbor_and_reports_loss)."""
    return k.startswith(V4_COUPLING_KEY_PREFIX) and k[len(V4_COUPLING_KEY_PREFIX):].isdigit()


def _check_forbidden(obj: Any, path: str = "$") -> None:
    if isinstance(obj, dict):
        for k, v in obj.items():
            if FORBIDDEN_KEY_RE.match(str(k)):
                raise CfgConvertError(
                    f"refusing to process document: forbidden key '{k}' at {path} -- a genuine "
                    "board backup never contains credentials; this tool never reads or emits them"
                )
            _check_forbidden(v, f"{path}.{k}")
    elif isinstance(obj, list):
        for i, v in enumerate(obj):
            _check_forbidden(v, f"{path}[{i}]")


def load_package(raw: str) -> dict:
    try:
        doc = json.loads(raw)
    except json.JSONDecodeError as exc:
        raise CfgConvertError(f"not valid JSON: {exc}") from exc
    if not isinstance(doc, dict) or doc.get("kind") != "kilnctl_backup":
        raise CfgConvertError("not a kilnctl_backup package (missing/wrong 'kind')")
    if "version" not in doc:
        raise CfgConvertError("package has no 'version' field")
    _check_forbidden(doc)
    _check_shape(doc)
    return doc


def _check_shape(doc: dict) -> None:
    """AUDIT5 LOW-2: odd files get one plain error line, never a traceback."""
    try:
        int(doc["version"])
    except (TypeError, ValueError):
        raise CfgConvertError(f"'version' must be a whole number, got {doc['version']!r}") from None
    for key in ("zones", "profiles"):
        if key in doc:
            if not isinstance(doc[key], list) or not all(isinstance(x, dict) for x in doc[key]):
                raise CfgConvertError(f"'{key}' must be a list of objects")
    for i, p in enumerate(doc.get("profiles", [])):
        segs = p.get("segments", [])
        if not isinstance(segs, list) or not all(isinstance(x, dict) for x in segs):
            raise CfgConvertError(f"profile {i}: 'segments' must be a list of objects")


def _read_text(path: str) -> str:
    """Reads a JSON file as text. Accepts UTF-8, UTF-8 with BOM and UTF-16 (what PowerShell's > writes)."""
    try:
        data = sys.stdin.buffer.read() if path == "-" else open(path, "rb").read()
    except OSError as exc:
        raise CfgConvertError(f"cannot read {path}: {exc.strerror or exc}") from exc
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        enc = "utf-16"
    elif data[:3] == b"\xef\xbb\xbf":
        enc = "utf-8-sig"
    else:
        enc = "utf-8"
    try:
        return data.decode(enc)
    except UnicodeDecodeError as exc:
        raise CfgConvertError(f"{path} is not readable text ({enc}): {exc.reason}") from exc


def _num_channels(doc: dict) -> int:
    """Widest channel index actually referenced by any coupling_c<N> key in
    the document, +1; falls back to len(zones) if no coupling key is present
    at all, since MAX31856_CHANNEL_COUNT itself is not carried in the
    document and this module has no firmware tree to read it from."""
    max_idx = -1
    for z in doc.get("zones", []):
        for k in z:
            if k.startswith(V4_COUPLING_KEY_PREFIX) and k[len(V4_COUPLING_KEY_PREFIX):].isdigit():
                max_idx = max(max_idx, int(k[len(V4_COUPLING_KEY_PREFIX):]))
    if max_idx >= 0:
        return max_idx + 1
    return max(len(doc.get("zones", [])), 1)


def _convert_zone(zone: dict, source_version: int, target_version: int,
                   num_channels: int, report: ConversionReport, scope: str) -> dict:
    out = copy.deepcopy(zone)

    # --- v2 shape: nothing to do going forward (additive, unconditionally
    # emitted once present) other than reporting what a v1 target must drop.
    if target_version < 2:
        for k in sorted(V2_ZONE_KEYS):
            if k in out:
                del out[k]
                report.add(scope, k, "dropped", "not representable at BACKUP_FORMAT_VERSION 1 (added in v2)")

    # --- v3 shape (fuzzy_strength_pct): additive; drop below v3.
    if target_version < 3:
        for k in sorted(V3_ZONE_KEYS):
            if k in out:
                del out[k]
                report.add(scope, k, "dropped", "not representable below BACKUP_FORMAT_VERSION 3")

    # --- Coupling representation: the one genuinely lossy shape change.
    coupling_cells = {}
    for k in list(out.keys()):
        if _is_coupling_cell_key(k):
            coupling_cells[int(k[len(V4_COUPLING_KEY_PREFIX):])] = out[k]

    if target_version >= 4:
        # Expand a legacy single-neighbor pair into the full row, if present
        # and the row isn't already there.
        if not coupling_cells and "coupling_coeff" in zone and "coupling_neighbor_zone" in zone:
            neighbor = int(zone["coupling_neighbor_zone"])
            coeff = zone["coupling_coeff"]
            for n in range(num_channels):
                out[_coupling_cell_key(n)] = coeff if n == neighbor else 0.0
            del out["coupling_coeff"]
            del out["coupling_neighbor_zone"]
            report.add(scope, "coupling_coeff/coupling_neighbor_zone", "derived",
                       f"expanded into coupling_c0..coupling_c{num_channels - 1} "
                       f"(only channel {neighbor} was nonzero; the rest are derived zeros, "
                       "not measurements)")
    else:
        # Collapsing v4's full row into v3-or-earlier's single-pair format.
        # Best effort: v3 can express exactly one neighbor. Keep the
        # strongest-magnitude nonzero off-diagonal cell; report every other
        # nonzero cell as dropped.
        nonzero = {n: v for n, v in coupling_cells.items() if v}
        if nonzero:
            chosen_n = max(nonzero, key=lambda n: abs(nonzero[n]))
            if target_version >= 3:
                out["coupling_coeff"] = nonzero[chosen_n]
                out["coupling_neighbor_zone"] = chosen_n
                report.add(scope, f"coupling_c{chosen_n}", "kept",
                           "collapsed into coupling_coeff/coupling_neighbor_zone")
            for n in nonzero:
                if n != chosen_n:
                    report.add(scope, f"coupling_c{n}", "dropped",
                               f"BACKUP_FORMAT_VERSION {target_version} can only express one "
                               f"coupling neighbor per zone; channel {chosen_n} (larger magnitude) "
                               "was kept instead")
        for k in list(out.keys()):
            if _is_coupling_cell_key(k):
                del out[k]
        if target_version < 3:
            for k in ("coupling_coeff", "coupling_neighbor_zone"):
                if k in out:
                    del out[k]
                    report.add(scope, k, "dropped", "coupling was not representable at all below v3")

    # --- Calibration: never fabricate, never drop-and-silently-forget.
    for k in sorted(CALIBRATION_KEYS):
        if k not in zone:
            # Nothing to report: an absent calibration value is not this
            # conversion's doing, and reporting "not present" for a field
            # that never existed in the source would just be noise on every
            # zone of every conversion. Presence is checked explicitly by
            # test_never_fabricates_calibration instead.
            continue
        # Present in source: always carried through untouched, regardless of
        # target version -- there is no version at which this key is
        # unrepresentable, and this module never derives a different value
        # for it.
        report.add(scope, k, "kept", "calibration value carried through unchanged; never re-derived")

    return out


def _convert_profile(profile: dict, source_version: int, target_version: int,
                      report: ConversionReport, scope: str) -> dict:
    # BACKUP_FORMAT_VERSION 6 added profile segment kinds (seg_kind/io_*) and
    # on_off_rules[]. A v5 reader ignores them and would restore a RELAY_IO
    # segment as a ZONE_RAMP, so a target below 6 DROPS them, loudly, instead
    # of carrying keys the target cannot represent. Everything else carries
    # through unchanged at every version.
    out = copy.deepcopy(profile)
    if target_version < 6:
        # AUDIT5 LOW-2: a relay on/off step (seg_kind != 0) has no meaning below v6. Dropping only its keys left it
        # as target 0 / ramp 0 / dwell 0, which an older board restores as a ramp to 0 C -- the very outcome this
        # drop is meant to prevent. Refuse the conversion and say which segment.
        for i, seg in enumerate(out.get("segments", [])):
            if seg.get("seg_kind", 0) not in (0, None):
                raise CfgConvertError(
                    f"{scope} segment {i} is a relay on/off step; BACKUP_FORMAT_VERSION {target_version} cannot "
                    "express it (an older board would restore it as a ramp to 0 C). Remove that segment from the "
                    "profile, or convert to version 6 or newer.")
        if out.pop("on_off_rules", None) is not None:
            report.add(scope, "on_off_rules", "dropped", "not representable below BACKUP_FORMAT_VERSION 6")
        for i, seg in enumerate(out.get("segments", [])):
            for k in ("seg_kind", "io_target", "io_state", "io_blocking", "io_leave_on_at_end"):
                if k in seg:
                    del seg[k]
                    report.add(f"{scope} segment {i}", k, "dropped",
                               "not representable below BACKUP_FORMAT_VERSION 6")
    return out


def convert(doc: dict, target_version: int) -> "tuple[dict, ConversionReport]":
    """Convert a loaded (and forbidden-key-checked) package dict to
    target_version. Returns (new_doc, report). Never mutates doc."""
    source_version = int(doc["version"])
    if target_version < 1:
        raise CfgConvertError(f"target version {target_version} is not a valid BACKUP_FORMAT_VERSION (>= 1)")
    if target_version > BACKUP_FORMAT_VERSION:
        raise CfgConvertError(
            f"target version {target_version} is newer than the newest this tool knows ({BACKUP_FORMAT_VERSION}); "
            "it cannot say what that version looks like")

    report = ConversionReport(source_version=source_version, target_version=target_version)
    num_channels = _num_channels(doc)

    out = {
        "kind": "kilnctl_backup",
        "version": target_version,
    }
    out["profiles"] = [
        _convert_profile(p, source_version, target_version, report, f"profile {p.get('id', i)}")
        for i, p in enumerate(doc.get("profiles", []))
    ]
    out["zones"] = [
        _convert_zone(z, source_version, target_version, num_channels, report,
                     f"zone {z.get('index', i)}")
        for i, z in enumerate(doc.get("zones", []))
    ]
    # BACKUP_FORMAT_VERSION 7 added the board topology (thermo_count/relay_count)
    # so a restore onto a factory-reset board can set it first. Below 7 the
    # keys are not representable and are dropped, reported.
    for key in ("thermo_count", "relay_count"):
        if key in doc:
            if target_version >= 7:
                out[key] = doc[key]
            else:
                report.add("document", key, "dropped", "not representable below BACKUP_FORMAT_VERSION 7")
    if "safety_tc_type" in doc:
        out["safety_tc_type"] = doc["safety_tc_type"]
    if "update_repo" in doc:  # WP9 top-level string, never version-gated
        out["update_repo"] = doc["update_repo"]
    # Top-level keys the firmware import restores but earlier passes of this
    # converter silently discarded. timing_profiles[] is the bundle each
    # zone's "timing_profile" index points into, so dropping it left those
    # indices dangling; it is version-independent and carried unchanged.
    if "timing_profiles" in doc:
        out["timing_profiles"] = copy.deepcopy(doc["timing_profiles"])
        report.add("document", "timing_profiles", "kept",
                   "named timing-profile bundle carried through unchanged")
    # Export-only / device-local keys stay out of the output by design (see
    # the module's drift-control comments), but are now REPORTED as dropped
    # so a caller sees the loss instead of it being silent.
    for key, why in (
        ("ct_map_informational_only", "export-only CT map; never restored (wiring hazard)"),
        ("k_ct_v_per_a_informational_only", "export-only CT gain; never restored (wiring hazard)"),
        ("kiln_configs", "device-local kiln_cfg_store slots; their embedded kiln packages are not "
                         "converted here -- use convert_config on each package"),
    ):
        if key in doc:
            report.add("document", key, "dropped", why)
    if "aux_outputs" in doc:  # spare-relay outputs: additive top-level array, never version-gated
        out["aux_outputs"] = copy.deepcopy(doc["aux_outputs"])
        report.add("document", "aux_outputs", "kept",
                   "spare-relay aux_outputs array carried through unchanged")

    # Additive optional top-level keys (relay_cycles wear counters and the
    # preference block backup_export_prefs() writes): never version-gated,
    # carried through unchanged when present.
    if "ramp_assist_stretch_max_pct" in doc:
        v = doc["ramp_assist_stretch_max_pct"]
        if isinstance(v, bool) or not isinstance(v, int) or not 0 <= v <= RAMP_ASSIST_STRETCH_MAX_PCT_LIMIT:
            raise CfgConvertError(
                f"ramp_assist_stretch_max_pct must be an integer 0..{RAMP_ASSIST_STRETCH_MAX_PCT_LIMIT}, got {v!r}")
    for key in ADDITIVE_TOP_LEVEL_KEYS:
        if key in doc:
            out[key] = copy.deepcopy(doc[key])
            report.add("document", key, "kept", f"additive top-level {key} carried through unchanged")

    if source_version == target_version:
        report.add("document", "version", "kept", "source and target versions are identical; document unchanged")

    return out, report


# ---------------------------------------------------------------------------
# "Convert to whatever version a live board currently understands" --
# closes the "restore never hands a board a package it cannot read" half of
# the requirement. Reuses the board's own GET /api/backup/export purely to
# read its "version" field; the (possibly large) rest of that response body
# is discarded unread. No new firmware endpoint required.
# ---------------------------------------------------------------------------

def fetch_board_backup_version(host: str, timeout_s: float = DEFAULT_HTTP_TIMEOUT_S) -> int:
    url = f"http://{host}/api/backup/export"
    try:
        with http_auth.urlopen(url, timeout=timeout_s) as resp:
            body = resp.read()
    except urllib.error.HTTPError as exc:
        raise CfgConvertError(f"board at {host} returned HTTP {exc.code} for {url}") from exc
    except urllib.error.URLError as exc:
        raise CfgConvertError(f"could not reach board at {host} ({url}): {exc.reason}") from exc
    try:
        doc = json.loads(body)
    except json.JSONDecodeError as exc:
        raise CfgConvertError(f"board at {host} returned non-JSON body from {url}") from exc
    if "version" not in doc:
        raise CfgConvertError(f"board at {host}'s own export has no 'version' field")
    return int(doc["version"])


# ---------------------------------------------------------------------------
# CLI
# ---------------------------------------------------------------------------

def _build_arg_parser() -> argparse.ArgumentParser:
    p = argparse.ArgumentParser(
        prog="kilnctrl-cfg-convert",
        description="Convert a kilnCtl backup package (GET /api/backup/export's JSON) between "
                    "BACKUP_FORMAT_VERSION values, in either direction, best effort. Forward "
                    "conversion follows firmware's own additive-field semantics; backward "
                    "conversion drops what the target version cannot express. Never fabricates "
                    "a calibration value, never reads or writes credentials.",
    )
    p.add_argument("input", help="path to the source backup JSON, or '-' for stdin")
    target = p.add_mutually_exclusive_group(required=True)
    target.add_argument("--to-version", type=int, help="target BACKUP_FORMAT_VERSION, e.g. 2")
    target.add_argument("--to-board", metavar="HOST",
                        help="convert to whatever BACKUP_FORMAT_VERSION this board's own "
                             "GET /api/backup/export currently reports, so a restore never "
                             "hands the board a package it cannot read (host:port or bare host, "
                             "e.g. 192.168.1.42 or 192.168.4.1)")
    p.add_argument("-o", "--output", help="path to write the converted package (default: stdout)")
    p.add_argument("--report", help="path to write the JSON conversion report (default: printed to stderr)")
    p.add_argument("--quiet", action="store_true", help="suppress the human-readable report on stderr")
    return p


def main(argv: Optional[list] = None) -> int:
    args = _build_arg_parser().parse_args(argv)

    try:
        raw = _read_text(args.input)
        doc = load_package(raw)
        target_version = args.to_version if args.to_version is not None else fetch_board_backup_version(args.to_board)
        out_doc, report = convert(doc, target_version)
    except CfgConvertError as exc:
        print(f"cfg_convert: error: {exc}", file=sys.stderr)
        return 1
    except (TypeError, ValueError, KeyError, AttributeError) as exc:
        print(f"cfg_convert: error: unexpected file layout ({type(exc).__name__}: {exc})", file=sys.stderr)
        return 1

    out_text = json.dumps(out_doc, indent=2) + "\n"
    if args.output:
        with open(args.output, "w", encoding="utf-8") as f:
            f.write(out_text)
    else:
        sys.stdout.write(out_text)

    if args.report:
        with open(args.report, "w", encoding="utf-8") as f:
            json.dump(report.to_dict(), f, indent=2)
            f.write("\n")
    if not args.quiet:
        print(report.text(), file=sys.stderr)

    return 0


if __name__ == "__main__":
    sys.exit(main())
