#!/usr/bin/env python3
"""Unit tests for kilnctrl.bench_test.cases_autotune -- AT-01..05's flow
logic (start/poll/abort/accept/matrix-read), every board call faked. See
test_bench_test_cases_heat.py for the fake-object pattern this follows.

Run with: python -m pytest tools/PcTools/tests/test_bench_test_cases_autotune.py -q
"""
from __future__ import annotations

import os
import sys
import unittest

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))

from kilnctrl.bench_test import cases_autotune as CA  # noqa: E402
from kilnctrl.bench_test import cases_heat as C  # noqa: E402
from kilnctrl.bench_test.registry import CaseResult, Verdict, get_case  # noqa: E402


class _Reading:
    def __init__(self, channel, temperature_c, valid=True):
        self.channel = channel
        self.temperature_c = temperature_c
        self.valid = valid


class _OkReason:
    def __init__(self, ok=True, error=None, reason=None):
        self.ok = ok
        self.error = error
        self.reason = reason

    def __bool__(self):
        return self.ok


class _Model:
    def __init__(self, k_gain_c_per_duty=38.0, tau_s=265.0, dead_time_s=20.0):
        self.k_gain_c_per_duty = k_gain_c_per_duty
        self.tau_s = tau_s
        self.dead_time_s = dead_time_s


class _Relay:
    def __init__(self, ku=1.0, tu_s=100.0, amplitude_c=5.0):
        self.ku = ku
        self.tu_s = tu_s
        self.amplitude_c = amplitude_c


class _Status:
    def __init__(
        self, state_name="idle", model_valid=True, actual_c=24.0, actual_valid=True,
        duty=0.0, model=None, relay_valid=True, relay=None, abort_reason="",
    ):
        self.state_name = state_name
        self.model_valid = model_valid
        self.actual_c = actual_c
        self.actual_valid = actual_valid
        self.duty = duty
        self.model = model or _Model()
        self.relay_valid = relay_valid
        self.relay = relay or _Relay()
        self.abort_reason = abort_reason


class _FakeAutotuneClient:
    def __init__(self, statuses=None, start_result=(True, ""), abort_result=None, accept_result=None):
        self._statuses = list(statuses or [_Status(state_name="done")])
        self.start_result = start_result
        self.abort_result = abort_result if abort_result is not None else _OkReason(ok=True)
        self.accept_result = accept_result if accept_result is not None else _OkReason(ok=False, reason="unsettled")
        self.start_calls = []
        self.abort_calls = 0
        self.accept_calls = []

    def get_status(self):
        if len(self._statuses) > 1:
            return self._statuses.pop(0)
        return self._statuses[0]

    def start(self, zone, method, step_duty_or_setpoint_c, relay_d=-1.0, relay_h_c=-1.0):
        self.start_calls.append((zone, method, step_duty_or_setpoint_c, relay_d, relay_h_c))
        return self.start_result

    def abort(self):
        self.abort_calls += 1
        return self.abort_result

    def accept(self, ack_unsettled=False):
        self.accept_calls.append(ack_unsettled)
        return self.accept_result


class _ZoneCfg:
    def __init__(self, index, pid_kp=1.0, pid_ki=0.1, pid_kd=0.0):
        self.index = index
        self.pid_kp = pid_kp
        self.pid_ki = pid_ki
        self.pid_kd = pid_kd


class _FakeControlClient:
    def __init__(self, zones=None):
        self._zones = zones or [_ZoneCfg(0), _ZoneCfg(1), _ZoneCfg(2)]

    def get_zones(self):
        return len(self._zones), 0b111, self._zones


class _FakeSafetyClient:
    def get_diag(self):
        return type("D", (), {"trip_reason": 0})()

    def get_link_stats(self):
        return type("S", (), {"crc_errors": 0, "timeouts": 0, "broadcast_dropped": 0})()


class _FakeIoClient:
    def __init__(self, relays=0):
        self.relays = relays

    def read(self):
        return type("St", (), {"relays": self.relays})()


class _FakeThermoClient:
    def __init__(self, readings):
        self._readings = readings

    def read(self):
        return self._readings


class _FakeSrv:
    def __init__(self, readings=None, autotune=None, control=None, io=None, safety=None):
        self._thermo = _FakeThermoClient(readings if readings is not None else [
            _Reading(0, 24.0), _Reading(1, 24.2), _Reading(2, 23.9),
        ])
        self._autotune = autotune or _FakeAutotuneClient()
        self._control = control or _FakeControlClient()
        self._io = io or _FakeIoClient()
        self._safety = safety or _FakeSafetyClient()


def _always_ok_preflight(ctx):
    ctx["capability_preflight_run"] = lambda preset, host, **kw: type(
        "R", (), {"ok": True, "board": type("B", (), {})()}
    )()


class _FakeRampAssist:
    """Fake /api/ramp_assist transport (ctx http_get_json/http_post_json)."""

    def __init__(self, enabled=False, accept_writes=True, restore_fails=False, events=None):
        self.events = events if events is not None else []
        self.enabled = enabled
        self.accept_writes = accept_writes
        self.restore_fails = restore_fails
        self.posts = []

    def get(self, path):
        return 200, {"enabled": self.enabled}

    def post(self, path, fields):
        value = fields["enabled"] == "1"
        self.posts.append(value)
        self.events.append(f"post:{int(value)}")
        if not self.accept_writes or (self.restore_fails and value):
            return 200, {"ok": False}
        self.enabled = value
        return 200, {"ok": True}


def _base_ctx(srv, ramp=None, **extra):
    ramp = ramp or _FakeRampAssist()
    ctx = {
        "srv": srv, "host": "10.0.0.5",
        "_now": lambda: 0.0, "_sleep": lambda s: None,
        "http_get_json": ramp.get, "http_post_json": ramp.post,
    }
    _always_ok_preflight(ctx)
    # Never reach the network for the zones-config read; default: unavailable.
    def _no_zones(host):
        raise RuntimeError("zones config unavailable in unit test")
    ctx["_get_zones_config"] = _no_zones
    ctx.update(extra)
    return ctx


class RampAssistHandlingTest(unittest.TestCase):
    """_with_ramp_assist_off is still used by OT-E08's heat wrapper."""

    @staticmethod
    def _body(ctx):
        return CaseResult(Verdict.PASS)

    def test_assist_already_off_is_never_written(self):
        ramp = _FakeRampAssist(enabled=False)
        ctx = _base_ctx(_FakeSrv(), ramp=ramp)
        result = CA._with_ramp_assist_off(ctx, self._body)
        self.assertEqual(result.verdict, Verdict.PASS)
        self.assertEqual(ramp.posts, [])

    def test_assist_on_is_disabled_for_the_case_then_restored(self):
        ramp = _FakeRampAssist(enabled=True)
        seen = {}

        def body(ctx):
            seen["enabled"] = ramp.enabled
            return CaseResult(Verdict.PASS)
        ctx = _base_ctx(_FakeSrv(), ramp=ramp)
        CA._with_ramp_assist_off(ctx, body)
        self.assertIs(seen["enabled"], False)
        self.assertEqual(ramp.posts, [False, True])
        self.assertFalse(ctx.get("_tainted"))

    def test_assist_restored_even_when_case_body_raises(self):
        ramp = _FakeRampAssist(enabled=True)

        def body(ctx):
            raise RuntimeError("boom")
        ctx = _base_ctx(_FakeSrv(), ramp=ramp)
        with self.assertRaises(RuntimeError):
            CA._with_ramp_assist_off(ctx, body)
        self.assertTrue(ramp.enabled)


class RemovedOneZoneCasesTest(unittest.TestCase):
    def test_at01_to_at04_skip_and_never_start_anything(self):
        for cid in ("AT-01", "AT-02", "AT-03", "AT-04", "AT-05"):
            autotune = _FakeAutotuneClient(statuses=[_Status(state_name="idle")])
            ctx = _base_ctx(_FakeSrv(autotune=autotune))
            result = get_case(cid).judge(ctx)
            self.assertEqual(result.verdict, Verdict.SKIP, cid)
            self.assertIn("all-zones autotune", result.reason)
            self.assertEqual(autotune.start_calls, [], cid)



def _zones_snapshot(k=48.0, tau=287.0):
    return {"zones": [{"index": 0, "model_k_dc": k, "model_tau_s": tau}, {"index": 1, "model_k_dc": 1.0, "model_tau_s": 1.0}]}


class AutotuneHarnessRegressionTest(unittest.TestCase):
    """First real-hardware run (20261003T191941Z_autotune) defects."""

    def test_precondition_accepts_done_and_aborted_not_running(self):
        for name in ("idle", "done", "aborted"):
            srv = _FakeSrv(autotune=_FakeAutotuneClient(statuses=[_Status(state_name=name)]))
            ok, reason = CA._autotune_not_running(_base_ctx(srv))
            self.assertTrue(ok, (name, reason))
        for name in ("settling", "stepping", "relay_approach", "relay_cycling"):
            srv = _FakeSrv(autotune=_FakeAutotuneClient(statuses=[_Status(state_name=name)]))
            ok, reason = CA._autotune_not_running(_base_ctx(srv))
            self.assertFalse(ok, name)
            self.assertIn(f"autotune is running (state={name})", reason)

