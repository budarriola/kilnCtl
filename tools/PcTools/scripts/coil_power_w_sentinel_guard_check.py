#!/usr/bin/env python3
"""Guard against zone_cfg_t::coil_power_w's 0.0f "not overridden" sentinel
being read as a real wattage anywhere new.

Background (docs/audits/joint_load_model_class_design_2026-09-11.md,
"R1. The total-power arithmetic" section): `coil_power_w` was added at
ZONES_CFG_VERSION 24->25 (dbd8ff52) as an OPTIONAL per-zone nameplate
override -- 0.0f means "not overridden, use an equal share of the
whole-kiln max_expected_power_w sum" (see zones_config_json.h's own field
comment and zones_http_post_parse.c's z%u_coilpower validation). This is a
real, wired, bidirectional field: the web UI (zones_page.html's `coilpower`
input) POSTs it, zones_http_post_parse.c validates and stores it,
zones_config_accessors.c persists it (NVS + cfg-fs dual-write, standard
pattern), and zones_http_get.c reads it back. It is NOT an instance of the
"consumer without producer" class documented in this repo's standing
practice notes -- an operator producer path exists end to end. Nobody has
used it yet because this bench's coils are nameplate-equal, which is the
expected, correct state, not a bug.

The one genuine hazard is the "reset one side of a pair" shape applied to a
sentinel instead of a counter: `coil_power_w`'s ONLY consumer today,
zone_sweep_expected_coil_current_a() (zones_current_sweep_engine.c), must
keep treating 0.0f as "fall back to the equal-share default" rather than as
a literal zero-watt coil (which would make every downstream
I_expected = P_share / mains_voltage_v silently evaluate to 0 A and report
a spurious nameplate mismatch against any real measured current). A joint
modelling document (the audit above) already almost made the same mistake
in the opposite direction -- treating the unset 0.0f as real, present data
for a P_total = sum(u_i * coil_power_w[i]) computation -- and caught itself
before landing any code.

This is NOT a general "does every declared field have a producer" check --
this repo has explicitly rejected over-broad checks of that shape before
(several per-zone fields are legitimately optional and default to 0/off).
What IS mechanically checkable, and is what this script enforces:

  1. `coil_power_w` must not appear in any firmware C/H file outside the
     known, reviewed plumbing (struct/JSON/HTTP/accessor layers) and the
     one reviewed consumer. A new file referencing the field is a NEW
     consumer or producer that has not been reviewed for the sentinel
     hazard above, so it fails loud rather than silently compiling.
  2. The one reviewed consumer must still contain the literal sentinel
     guard (`coil_power_w_override > 0.0f`) that distinguishes "overridden"
     from "not overridden" -- if that guard is ever weakened or removed,
     0.0f becomes a real wattage and every derived expected-current
     computation for every zone silently reads 0 A.

Usage: python coil_power_w_sentinel_guard_check.py <repo_root>
Exit 0 = clean, 1 = an unreviewed reference or a missing/weakened guard.
"""
from __future__ import annotations

import sys
from pathlib import Path

FIELD = "coil_power_w"

# Every firmware file allowed to reference coil_power_w at all. Each one has
# been read and reasoned about for this check; a new file appearing in a
# `grep -rl coil_power_w` run that isn't listed here has not been, so it
# fails rather than silently gaining a new producer/consumer.
ALLOWED_FILES = {
    "firmware/KilnFW/App/drivers/persist/zones_config_json.h",
    "firmware/KilnFW/App/drivers/persist/zones_config_json.c",
    "firmware/KilnFW/App/drivers/persist/zones_config_migrate.c",
    "firmware/KilnFW/App/drivers/persist/zones_config_accessors.c",
    "firmware/KilnFW/App/drivers/persist/zones_config_accessors.h",
    "firmware/KilnFW/App/drivers/persist/zones_http_internal.h",
    "firmware/KilnFW/App/drivers/http/zones_http_get.c",
    "firmware/KilnFW/App/drivers/http/zones_http_post_parse.c",
    "firmware/KilnFW/App/drivers/control/zones_current_sweep_task.c",
    "firmware/KilnFW/App/drivers/control/zones_current_sweep_engine.c",
    # 2026-09-14: test_zones_http.c's autotune_baseline_k_dc GET test
    # mentions coil_power_w only in a comment, listing it alongside
    # hyst_c/ease_off_window_mult as another 0-sentinel field on the same
    # endpoint that must be emitted raw -- it does not read, write, or do
    # arithmetic with the field. Reviewed: no new producer/consumer, no
    # sentinel hazard.
    "firmware/KilnFW/App/test/test_zones_http.c",
    # 2026-09-16 (backup round-trip gap closure, owner request "back up my
    # CT normals / restore the same runnable config"): backup_export.c reads
    # coil_power_w via zones_config_get_coil_power_w() and emits it VERBATIM,
    # 0.0f included -- it round-trips the stored value (and its sentinel
    # meaning) exactly, never re-deriving or defaulting it. backup_import.c
    # writes it back only when the imported JSON actually carries the key
    # (has_coil_power_w), so an older backup that omits the field leaves the
    # live value (sentinel or real) untouched, matching every other optional
    # field's "omit preserves current" convention in this file. Neither file
    # does arithmetic with the value or treats 0.0f as a real zero-watt coil
    # -- reviewed, no new sentinel hazard. test_backup_import.c only feeds a
    # distinctive nonzero value (2750.5) through the same round trip.
    "firmware/KilnFW/App/drivers/http/backup_export.c",
    "firmware/KilnFW/App/drivers/http/backup_import.c",
    "firmware/KilnFW/App/test/test_backup_import.c",
    # 2026-12-28 (backup against the real stores): test_backup_real_stores.c fills the field with random nonzero watts and
    # compares it after an export and a restore. It does no arithmetic with it and never reads 0.0f as a zero-watt coil.
    "firmware/KilnFW/App/test/test_backup_real_stores.c",
    # 2026-12-28 (CFGOWN): kiln_cfg_store.c kiln_hardware_same() only compares the stored values of two configurations for
    # equality. "Not overridden" (0.0f) against an explicit power counts as another kiln, which clears the measured currents:
    # the safe side. No arithmetic, never read as a zero-watt coil.
    "firmware/KilnFW/App/drivers/persist/kiln_cfg_store.c",
    # 2026-09-24 (b9a01fd0, zones blob golden test): ZF(coil_power_w) fills
    # the field with a distinct float via the same generic ZBG_F macro used
    # for every other float field in zone_cfg_t, to pin the struct's
    # serialized byte layout -- it does not read, interpret, or do
    # arithmetic with the sentinel meaning of 0.0f. Reviewed: no new
    # producer/consumer, no sentinel hazard.
    "firmware/KilnFW/App/test/test_zones_blob_golden.c",
    # 2026-12-21 (wizsize, first-heat limit): autotune_engine_allzones.c az_kiln_power_w() reads the per-zone power through
    # zones_config_get_coil_power_w() ONLY to estimate the whole-kiln heating power for the first-heat rate estimate. It honours
    # the sentinel: a zone whose value is not above 0 W means "not overridden", so the zone-sum source is skipped entirely (it never
    # sums a 0.0f as a real zero-watt coil) and the next source (Pico nameplate, then mains x measured current) is used. The
    # estimate is for that start-time limit only: it never feeds a trip, a ratio check or the CT expected-current path. The three test
    # files below only program that getter through stubs (autotune_engine_host_stubs.h, sim_autotune_e3q.c's wizsize setup,
    # test_autotune_engine_prestart.c's source-order test). Reviewed: no new sentinel hazard.
    "firmware/KilnFW/App/drivers/control/autotune_engine_allzones.c",
    "firmware/KilnFW/App/test/autotune_engine_host_stubs.h",
    "firmware/KilnFW/App/test/sim_autotune_e3q.c",
    "firmware/KilnFW/App/test/test_autotune_engine_prestart.c",
    # 2026-12-24 (g4follow3, guard 4 true follow, rule E): profile_executor_ridethru.c g4follow_weak_element() reads the per-zone
    # power through zones_config_get_coil_power_w() ONLY to normalise measured element current (amps / nameplate watts) when
    # comparing a stalled zone with its working peers. It honours the sentinel: g4follow_rule_e() takes the normalised branch only
    # when the own value and every compared peer value is finite and above 0 W; a single 0.0f ("not overridden") switches the whole
    # comparison to plain currents with the stricter fallback ratio, so a 0.0f is never divided by and never read as a zero-watt
    # coil. profile_executor_internal.h only names the field in the comments of the two ratio constants. The two test files program
    # the getter through stubs (sim_realexec.c RX_COIL_W, default off; test_profile_executor_prestart.c rule E boundary tests,
    # including the mixed set that must fall back). Reviewed twice by Opus (2026-12-24): no new sentinel hazard.
    "firmware/KilnFW/App/drivers/control/profile_executor_ridethru.c",
    "firmware/KilnFW/App/drivers/control/profile_executor_internal.h",
    "firmware/KilnFW/App/test/sim_realexec.c",
    "firmware/KilnFW/App/test/test_profile_executor_prestart.c",
    # 2026-12-25 (ONEZ-PLANT, one-zone ownerkiln rows): the two sim harnesses only program the stubbed store. sim_autotune_m1.c
    # writes the wizard power for the one-zone plant (zone 0 = 10800 W, a real value) and 0.0f on the other channels, where 0.0f
    # keeps its meaning "not overridden". sim_tube_study.c part_onez_pin reads zone 0 back to pin that value and then writes 0.0f
    # to every channel to restore "not set" for the parts that follow. Neither does arithmetic with the value or treats 0.0f as a
    # zero-watt coil; the only consumer reached is az_kiln_power_w() (reviewed above). Reviewed by the coordinator at landing: no
    # new sentinel hazard.
    "firmware/KilnFW/App/test/sim_autotune_m1.c",
    "firmware/KilnFW/App/test/sim_tube_study.c",
    # 2026-12-24 (cost-e1, per-run energy): run_energy_feed.c feed_refresh_nameplates() reads the per-zone power through
    # zones_config_get_coil_power_w() ONLY as the nameplate for the estimated (no trusted current sensor) energy figure. It honours
    # the sentinel: run_energy_zone_nameplate_w() uses the own value only when it is finite and above 0 W; a 0.0f ("not overridden")
    # falls back to an equal share of the whole-kiln nameplate (the rule zone_sweep_expected_coil_current_a() uses), and when that
    # is unknown too the zone counts 0 Wh and the run is flagged NAMEPLATE_MISSING, so a 0.0f is never read as a real zero-watt
    # coil without a flag. The figure is display and cost only: it never feeds a trip, a ratio check or the CT expected-current
    # path. Reviewed by Opus three times (2026-12-24) and by the coordinator at landing: no new sentinel hazard.
    "firmware/KilnFW/App/drivers/persist/run_energy_feed.c",
}

# The one file that actually consumes the value (does arithmetic with it,
# rather than just moving it between wire/storage formats), and the exact
# guard pattern that must still gate that arithmetic.
CONSUMER_FILE = "firmware/KilnFW/App/drivers/control/zones_current_sweep_engine.c"
REQUIRED_GUARD = "coil_power_w_override > 0.0f"

FIRMWARE_EXTS = (".c", ".h")
SEARCH_ROOTS = ["firmware/KilnFW"]


def check(repo_root: Path) -> list[str]:
    failures: list[str] = []

    for root_rel in SEARCH_ROOTS:
        root = repo_root / root_rel
        if not root.is_dir():
            failures.append(f"{root_rel}: directory not found -- check is stale")
            continue
        for path in root.rglob("*"):
            if path.suffix not in FIRMWARE_EXTS or not path.is_file():
                continue
            rel = path.relative_to(repo_root).as_posix()
            try:
                text = path.read_text(encoding="utf-8", errors="ignore")
            except OSError:
                continue
            if FIELD not in text:
                continue
            if rel not in ALLOWED_FILES:
                failures.append(
                    f"{rel}: references {FIELD!r} but is not in ALLOWED_FILES -- "
                    "this is a new producer/consumer that has not been reviewed for "
                    "the 0.0f 'not overridden' sentinel hazard (see this script's "
                    "module docstring). Review it, then add it to ALLOWED_FILES."
                )

    consumer_path = repo_root / CONSUMER_FILE
    if not consumer_path.is_file():
        failures.append(f"{CONSUMER_FILE}: file not found -- check is stale, update CONSUMER_FILE")
    else:
        text = consumer_path.read_text(encoding="utf-8", errors="ignore")
        if REQUIRED_GUARD not in text:
            failures.append(
                f"{CONSUMER_FILE}: missing required sentinel guard {REQUIRED_GUARD!r} -- "
                f"without it, {FIELD}=0.0f ('not overridden') is read as a real zero-watt "
                "coil instead of falling back to the equal-share default, so every "
                "derived expected current silently becomes 0 A"
            )

    return failures


def main(argv: list[str]) -> int:
    if len(argv) != 2:
        print("usage: coil_power_w_sentinel_guard_check.py <repo_root>", file=sys.stderr)
        return 2
    repo_root = Path(argv[1]).resolve()
    failures = check(repo_root)
    if failures:
        print("COIL_POWER_W SENTINEL GUARD CHECK: FAILED")
        for f in failures:
            print(f"  {f}")
        return 1
    print(
        "COIL_POWER_W SENTINEL GUARD CHECK: ok -- no unreviewed references, "
        "sentinel guard intact"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv))
