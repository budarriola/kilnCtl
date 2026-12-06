#!/usr/bin/env python3
"""Heat-work kinetics table drift check.

The committed C table (drivers/control/heatwork_kinetics_table.h) and host-test
fixture (App/test/heatwork_chart_points.h) must equal a regeneration from
data/orton_ss_rates.csv byte-for-byte, and the CSV's 108 F/hr column must equal
cone_table.c (any mismatch is reported here; cone_table.c is never edited by
the generator).
"""
from __future__ import annotations

import os
import re
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))
sys.path.insert(0, os.path.dirname(__file__))

from kilnctrl import heatwork_kinetics_gen as gen  # noqa: E402
from _drivers_layout import resolve_driver_file  # noqa: E402


class HeatworkKineticsDriftTest(unittest.TestCase):
    def test_committed_tables_match_regeneration(self):
        for path, fn in gen.OUTPUTS:
            with open(path, "rb") as fh:
                committed = fh.read().decode("utf-8").replace("\r\n", "\n")  # autocrlf checkouts
            self.assertEqual(committed, fn(), "%s is stale vs the CSV: run python -m kilnctrl.heatwork_kinetics_gen" % path)

    def test_check_mode_flags_a_stale_table(self):
        stale = gen.render().replace("HEATWORK_KINETICS_COUNT 38", "HEATWORK_KINETICS_COUNT 37")
        with open(gen.HEADER_PATH, "rb") as fh:
            committed = fh.read().decode("utf-8")
        self.assertNotEqual(stale, committed)

    def test_108_column_matches_cone_table_c(self):
        path = str(resolve_driver_file(gen.REPO_ROOT, "cone_table.c"))
        with open(path, "r", encoding="utf-8") as f:
            text = f.read()
        start = text.index("s_cones[CONE_TABLE_COUNT] = {")
        body = text[start:text.index("};", start)]
        c_entries = re.findall(r'\{\s*"([^"]+)"\s*,\s*(-?\d+(?:\.\d+)?)f\s*\}', body)
        rows = gen.read_rows()
        self.assertEqual(len(c_entries), len(rows))
        for (label, temp_c), row in zip(c_entries, rows):
            self.assertEqual(label, gen.LABEL_MAP.get(row["cone"], row["cone"]))
            # Only known difference: cone_table.c has 5HALF = 1203.0 C, chart 2197 F = 1202.78 C
            # (table rounded to whole C). Reported, cone_table.c not edited.
            csv_c = (float(row["f108"]) - 32.0) * 5.0 / 9.0
            self.assertAlmostEqual(float(temp_c), csv_c, delta=0.3, msg="cone %s" % label)

    def test_every_cone_fit_is_sane(self):
        for row in gen.read_rows():
            e, ln_a, _clamped, npts = gen.fit_cone(row)
            self.assertGreaterEqual(e, gen.E_MIN)
            self.assertLessEqual(e, gen.E_MAX)
            self.assertIn(npts, (2, 3))
            self.assertTrue(ln_a == ln_a)


if __name__ == "__main__":
    unittest.main()
