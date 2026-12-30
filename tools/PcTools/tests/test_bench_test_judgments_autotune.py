#!/usr/bin/env python3
"""Unit tests for the AT-*/HP-03/HP-07 pure judge functions added in Wave 3
part A -- see test_bench_test_judgments.py for the smoke-suite judges this
mirrors in style. No board access; every input is synthetic.

Run with: python -m pytest tools/PcTools/tests/test_bench_test_judgments_autotune.py -q
"""
from __future__ import annotations

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))

from kilnctrl.bench_test import judgments as J  # noqa: E402
from kilnctrl.bench_test.registry import Verdict  # noqa: E402








class JudgeOnOffZoneCyclingTest(unittest.TestCase):
    def test_passes_with_toggles_and_in_band_temps(self):
        result = J.judge_on_off_zone_cycling(
            relay_states=[True, False, True, False], temps_c=[34.0, 35.0, 33.5, 34.5],
            target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.PASS)

    def test_inconclusive_with_too_few_samples(self):
        result = J.judge_on_off_zone_cycling(
            relay_states=[True], temps_c=[34.0], target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.INCONCLUSIVE)

    def test_fails_when_relay_never_toggles(self):
        result = J.judge_on_off_zone_cycling(
            relay_states=[True, True, True], temps_c=[34.0, 34.0, 34.0], target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.FAIL)
        self.assertIn("toggled", result.reason)

    def test_fails_when_temperature_strays_out_of_band(self):
        result = J.judge_on_off_zone_cycling(
            relay_states=[True, False, True], temps_c=[34.0, 60.0, 34.0], target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.FAIL)
        self.assertIn("strayed", result.reason)

    def test_passes_when_ramp_up_from_ambient_precedes_in_band_cycling(self):
        """HP-03 regression: the run starts at ambient, well outside the
        band, and only converges to cycle in-band later. Judging every
        sample from profile start (the pre-fix behaviour) failed this
        expected ramp-up; only samples from the first in-band arrival
        onward are judged for straying."""
        result = J.judge_on_off_zone_cycling(
            relay_states=[True, True, True, False, True, False],
            temps_c=[10.0, 20.0, 30.0, 35.0, 33.5, 34.5],
            target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.PASS, result.reason)

    def test_fails_not_inconclusive_when_never_reaches_band(self):
        """A run that never arrives in band must still FAIL -- not pass
        vacuously because zero post-arrival samples were judged."""
        result = J.judge_on_off_zone_cycling(
            relay_states=[True, False, True, False],
            temps_c=[10.0, 15.0, 20.0, 25.0],
            target_c=34.0, hyst_c=2.0,
        )
        self.assertEqual(result.verdict, Verdict.FAIL)
        self.assertIn("never reached band", result.reason)


class JudgeFaultedRunTest(unittest.TestCase):
    def test_passes_on_a_clean_provoked_fault_and_clear(self):
        result = J.judge_faulted_run(
            state_name="faulted", faulted=True, fault_guard=5, ack_ok=True, post_ack_state="idle",
        )
        self.assertEqual(result.verdict, Verdict.PASS)

    def test_fails_when_never_faulted(self):
        result = J.judge_faulted_run(
            state_name="running", faulted=False, fault_guard=None, ack_ok=True, post_ack_state="running",
        )
        self.assertEqual(result.verdict, Verdict.FAIL)

    def test_fails_on_the_wrong_guard(self):
        result = J.judge_faulted_run(
            state_name="faulted", faulted=True, fault_guard=3, ack_ok=True, post_ack_state="idle",
        )
        self.assertEqual(result.verdict, Verdict.FAIL)
        self.assertIn("fault_guard", result.reason)

    def test_fails_when_ack_refused(self):
        result = J.judge_faulted_run(
            state_name="faulted", faulted=True, fault_guard=5, ack_ok=False, post_ack_state="faulted",
        )
        self.assertEqual(result.verdict, Verdict.FAIL)

    def test_fails_when_still_faulted_after_ack(self):
        result = J.judge_faulted_run(
            state_name="faulted", faulted=True, fault_guard=5, ack_ok=True, post_ack_state="faulted",
        )
        self.assertEqual(result.verdict, Verdict.FAIL)
        self.assertIn("still", result.reason)


if __name__ == "__main__":
    unittest.main()
