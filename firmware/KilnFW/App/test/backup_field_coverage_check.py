#!/usr/bin/env python3
"""backup_field_coverage_check.py -- every stored zones-config field must be in the backup, or be excluded on purpose.

The X-macro tables ZONE_CFG_FIELDS, ZONES_CFG_FIELDS and ZONE_TIMING_PROFILE_FIELDS in drivers/persist/zones_config_accessors.c
list every field the zones store persists (a compile-time assert there keeps them complete). A field that is stored but not
written by backup_export.c is lost on a restore. This check reads the tables, looks for the quoted key in backup_export.c and
fails for any field that is neither exported nor listed in EXCLUDED below with a reason.

Usage: python backup_field_coverage_check.py [repo_root]
"""
import re
import sys
from pathlib import Path

ACCESSORS = "firmware/KilnFW/App/drivers/persist/zones_config_accessors.c"
EXPORT = "firmware/KilnFW/App/drivers/http/backup_export.c"
IMPORT = "firmware/KilnFW/App/drivers/http/backup_import.c"
TABLES = ("ZONE_CFG_FIELDS", "ZONES_CFG_FIELDS", "ZONE_TIMING_PROFILE_FIELDS")

# name -> reason it is deliberately not in the backup
EXCLUDED = {
    "version": "storage format version, set by the board's own migration chain",
    "tuning_seq": "a counter the board bumps on every tuning write; deliberately not restorable (backup_import.c)",
    "timing_profile_count": "the length of the timing_profiles array in the file",
}

# stored field -> the (shorter or per-cell) key backup_export.c actually writes
ALIASES = {
    "coupling_coeff": "coupling_c",
    "coupling_tau_s": "coupling_tau_c",
    "coupling_dead_time_s": "coupling_dead_time_c",
    "kiln_volume_dl": "kiln_volume_l",
    "guard_progress_duty_min": "progress_duty_min",
    "guard_progress_window_s": "progress_window_s",
    "guard_drift_hysteresis_c": "drift_hysteresis_c",
    "guard_frozen_eps_c": "frozen_eps_c",
    "guard_cross_zone_period_s": "cross_zone_period_s",
}


def table_fields(src, table):
    m = re.search(r"#define\s+" + table + r"\(F\)((?:[^\n]*\\\n)+[^\n]*)", src)
    if not m:
        return None
    return re.findall(r"F\(\s*\w+\s*,\s*(\w+)\s*,", m.group(1))


def main():
    root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parents[4]
    src = (root / ACCESSORS).read_text(encoding="utf-8", errors="replace")
    exp = (root / EXPORT).read_text(encoding="utf-8", errors="replace")
    imp = (root / IMPORT).read_text(encoding="utf-8", errors="replace")
    missing, total = [], 0
    for t in TABLES:
        fields = table_fields(src, t)
        if not fields:
            print("BACKUP FIELD COVERAGE CHECK: FAILED, could not read table %s (shape changed?)" % t)
            return 1
        for f in fields:
            total += 1
            if f in EXCLUDED:
                continue
            key = ALIASES.get(f, f)
            if not re.search(r'\\"' + re.escape(key) + r'(%u)?\\"', exp):
                missing.append((t, f, "export"))
            elif not re.search(r'"' + re.escape(key) + r'(%u)?"', imp):
                missing.append((t, f, "import"))
    stale = [k for k in EXCLUDED if not any(k in (table_fields(src, t) or []) for t in TABLES)]
    for t, f, side in missing:
        print("  stored field %s.%s is not %s in backup_%s.c and not in EXCLUDED" % (t, f, "written" if side == "export" else "read back", side))
    for k in stale:
        print("  EXCLUDED lists %s, which is no longer a stored field" % k)
    if missing or stale:
        print("BACKUP FIELD COVERAGE CHECK: FAILED")
        return 1
    print("BACKUP FIELD COVERAGE CHECK: OK (%d stored fields, each exported and read back, or excluded with a reason)" % total)
    return 0


sys.exit(main())
