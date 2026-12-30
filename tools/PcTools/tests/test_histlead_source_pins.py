"""histlead: source pins for what the host harness cannot reach (the executor task loop's history/trace sample site).

The ring and the trace must store the MEASURED reading (actual_cal_c) plus the lead, never the compensated actual_c.
history_sample_zone() is unit tested in test_profile_executor_prestart.c; these pins prove the task loop calls it and
hands its outputs to the ring and to the durable trace.
"""
import os
import re
import unittest

_ROOT = os.path.normpath(os.path.join(os.path.dirname(__file__), "..", "..", ".."))
_EXEC = os.path.join(_ROOT, "firmware", "KilnFW", "App", "drivers", "control", "profile_executor.c")


def _src() -> str:
    with open(_EXEC, "r", encoding="utf-8") as fh:
        return fh.read()


class SampleSitePins(unittest.TestCase):
    def test_helper_stores_calibrated_reading(self):
        m = re.search(r"static inline void history_sample_zone\(.*?\n\}", _src(), re.S)
        self.assertIsNotNone(m)
        self.assertIn("z->actual_cal_c", m.group(0))
        self.assertIn("z->tc_lag_corr_c", m.group(0))
        self.assertNotIn("z->actual_c", m.group(0).replace("z->actual_cal_c", ""))

    def test_task_loop_uses_helper_for_ring_and_trace(self):
        s = _src()
        self.assertIn("history_sample_zone(hz, &actual_c[zi], &lead_c[zi]);", s)
        self.assertIn("actual_c, lead_c, duty, guard, inactive_mask);", s)  # history_pack
        self.assertIn("actual_c, lead_c, duty, s_exec.segment_index);", s)  # firing_trace_note
        self.assertNotIn("actual_c[zi] = hz->actual_valid ? hz->actual_c", s)


if __name__ == "__main__":
    unittest.main()
