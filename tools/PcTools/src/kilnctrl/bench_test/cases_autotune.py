"""AT-* cases -- autotune on the 4W fixture (plan doc section 3.5, Wave 3
part A).

Every case that starts an autotune run refuses unless the board has RESTED
per the plan's rest gate (``cases_heat._rest_gate``, reused rather than
duplicated -- residual heat biases the fitted gain low, memory
project_autotune_needs_rested_baseline) and MUST leave autotune idle in
``finally`` (``_cleanup_autotune``: abort if still running, never raises).
Ramp assist must be off for a fit (AT-01's stated precondition). A case that
finds it on reads the original value (``GET /api/ramp_assist``), disables it
for the case (``_with_ramp_assist_off``), and restores the original in the
same case's ``finally`` (plan section 6 rule 2); a restore that cannot be
confirmed sets ``ctx["_tainted"]`` so the run is marked ``tainted``. A route
that cannot be read at all is not a hard gate (nothing was changed, nothing to
restore); an enabled assist that cannot be turned off SKIPs the case.

AT-02 (abort immediacy) and AT-03 (accept-guard-on-an-unsettled-fit) are,
in the plan's table, described against "AT-01 running" / "an unsettled fit
(AT-01 aborted early)" -- i.e. sharing a single live window with another
case. This package's runner executes cases sequentially in one process over
one board connection, the same constraint every other case here already
lives under (HP-04's pause/resume is one case doing both steps itself, not
two cases sharing a window) -- so AT-02 starts and aborts its OWN short
step run early (never AT-01's, which is left alone to reach a full,
converged fit) and AT-03 ``depends_on`` AT-02 (plan section 5.3: at most
one dependency, small in scope) and reads back the unsettled state AT-02
left behind rather than starting or aborting anything itself. (All of AT-01..AT-05
now report SKIP: the one-zone start and the matrix route were removed.)

Never calls ``autotune_accept(ack_unsettled=True)`` (AT-03's single guarded
probe always passes the default ``False`` -- plan section 6 rule 3), never
edits ``RULE_TABLE``/schedule tables, never flashes, never writes
``abs_max_temp_c``.
"""
from __future__ import annotations

import re
import time
from typing import Any, Dict, Optional, Tuple

from . import judgments as J
from .cases_heat import _capability_preflight_ok, _rest_gate, _srv, _zone_temps
from .. import zones_http_client
from .cases_smoke import _http_get_json
from .cases_web_rw import _get_json as _authed_get_json, _post_json as _authed_post_json
from .registry import CaseResult, Verdict, get_case

#: Bench-appropriate step size for AT-01/AT-02 (plan section 3.5: "with the
#: bench-appropriate step size") -- large enough to produce a clean fit on
#: a ~4W fixture (memory project_bench_is_a_4w_test_fixture) without
#: chasing the full-scale duty range.
AT_STEP_DUTY = 0.5
#: AT-04's relay-method target setpoint/amplitude/hysteresis, same
#: bench-scale reasoning as AT_STEP_DUTY.
AT_RELAY_SETPOINT_OFFSET_C = 15.0
AT_RELAY_DUTY_AMPLITUDE = 0.5
AT_RELAY_HYSTERESIS_C = 1.0

MAX_TEMP_LIMIT_C = 70.0
REST_BAND_C = 2.0
AT02_ABORT_AFTER_S = 30.0
AT02_TIMEOUT_S = 5.0


_RAMP_ASSIST_PATH = "/api/ramp_assist"


def _ramp_assist_enabled(ctx: dict) -> Tuple[Optional[bool], str]:
    """Current ``enabled`` flag, or ``(None, why)`` when the route cannot be
    read (no host, non-200, unexpected shape)."""
    if not ctx.get("host") and ctx.get("http_get_json") is None:
        return None, "no host in ctx"
    status, body = _authed_get_json(ctx, _RAMP_ASSIST_PATH)
    if status != 200 or not isinstance(body, dict) or "enabled" not in body:
        return None, f"GET {_RAMP_ASSIST_PATH}: status={status}"
    return bool(body["enabled"]), ""


def _ramp_assist_set(ctx: dict, enabled: bool) -> bool:
    """POST the value and confirm by read-back; never raises. The read-back
    alone decides success: a failed POST that leaves the board already at
    the wanted value (state never changed) is not a failure."""
    try:
        _authed_post_json(ctx, _RAMP_ASSIST_PATH, {"enabled": "1" if enabled else "0"})
    except Exception:
        pass
    try:
        now_enabled, _why = _ramp_assist_enabled(ctx)
    except Exception:
        return False
    return now_enabled is enabled


def _with_ramp_assist_off(ctx: dict, body_fn) -> CaseResult:
    """Run ``body_fn(ctx)`` with ramp assist off. If it was on, disable it
    first and restore it in ``finally`` (if the restore cannot be confirmed:
    ``ctx["_tainted"]``, and the verdict becomes FAIL with the note in the
    reason, as ``cases_heat`` does for HP-03/HP-07). If the route is
    unreadable, proceed unchanged (the fit itself fails if assist interfered)."""
    original, why = _ramp_assist_enabled(ctx)
    changed = False
    try:
        if original:
            changed = True  # restore even if the disable only half-applied
            if not _ramp_assist_set(ctx, False):
                return CaseResult(
                    Verdict.SKIP, reason="ramp assist is enabled and could not be disabled for the case"
                )
        result = body_fn(ctx)
    finally:
        restored = True
        if changed:
            restored = _ramp_assist_set(ctx, True)
            if not restored:
                ctx["_tainted"] = True
    if changed and not restored:
        note = "ramp assist was enabled before the case and could NOT be restored -- run tainted"
        combined = f"{result.reason}; {note}" if result.reason else note
        return CaseResult(
            Verdict.FAIL, reason=combined, observed=result.observed,
            expected=result.expected, evidence=list(result.evidence) + [note],
        )
    return result


#: Engine states in which a new run may start. Firmware's autotune engine
#: stays in ``done``/``aborted`` after a run until the next start, and
#: ``autotune_engine_abort()`` is a no-op unless a run is in progress, so
#: ``idle`` alone is not reachable after the first run.
_NOT_RUNNING_STATES = ("idle", "done", "aborted")


def _autotune_not_running(ctx: dict) -> Tuple[bool, str]:
    srv = _srv(ctx)
    try:
        st = srv._autotune.get_status()
    except Exception as exc:
        return False, f"autotune_get_status raised {type(exc).__name__}: {exc}"
    if st.state_name not in _NOT_RUNNING_STATES:
        return False, f"autotune is running (state={st.state_name})"
    return True, ""


def _committed_plant_model(ctx: dict) -> Tuple[Optional[float], Optional[float]]:
    """Zone 0's committed plant-model ``k``/``tau`` from the live zones config
    (``GET /api/zones`` per-zone ``model_k_dc``/``model_tau_s``, read only), each None when unavailable or not > 0."""
    host = ctx.get("host")
    if not host:
        return None, None
    get_zones = ctx.get("_get_zones_config", zones_http_client.get_zones)
    try:
        snapshot = get_zones(host)
    except Exception:
        return None, None

    def _pos(v):
        if isinstance(v, bool) or not isinstance(v, (int, float)) or not v > 0:
            return None
        return float(v)

    for zone in (snapshot.get("zones") if isinstance(snapshot, dict) else None) or []:
        if zone.get("index") == 0:
            return _pos(zone.get("model_k_dc")), _pos(zone.get("model_tau_s"))
    return None, None


def _expected_model_kwargs(ctx: dict) -> Tuple[dict, dict]:
    """(kwargs for ``judge_autotune_fit``, extra observed fields)."""
    k, tau = _committed_plant_model(ctx)
    kwargs: dict = {}
    if k is not None:
        kwargs["k_expected_c_per_duty"] = k
    if tau is not None:
        kwargs["tau_expected_s"] = tau
    return kwargs, {
        "k_expected_c_per_duty": kwargs.get("k_expected_c_per_duty", 38.0),
        "tau_expected_s": kwargs.get("tau_expected_s", 265.0),
        "k_expected_source": "zones_config" if k is not None else "default",
        "tau_expected_source": "zones_config" if tau is not None else "default",
    }


def _with_extra_observed(result: CaseResult, extra: dict) -> CaseResult:
    result.observed = {**(result.observed or {}), **extra}
    return result


def _cleanup_autotune(ctx: dict) -> None:
    """Best-effort: abort whatever is left running. Never raises -- mirrors
    ``cases_heat._cleanup_bench_profile``'s discipline (a cleanup failure
    must not mask the case's own verdict)."""
    srv = _srv(ctx)
    try:
        srv._autotune.abort()
    except Exception:
        pass


def _relays_off(ctx: dict) -> Optional[bool]:
    """``io_read()``'s relay bitmask, all-zero -- None (not a crash) if the
    read fails, so callers can report INCONCLUSIVE for that half of a
    check rather than a silent PASS."""
    srv = _srv(ctx)
    try:
        state = srv._io.read()
    except Exception:
        return None
    return state.relays == 0


def _at_preflight(ctx: dict) -> Tuple[bool, str]:
    """AT-01/AT-02/AT-04 precondition chain: capability_preflight ok, then
    autotune not running -- in that order, so the reason reported names whichever
    gate actually failed. Ramp assist is handled separately
    (``_with_ramp_assist_off``): it is disabled for the case, not a gate."""
    ok, reason = _capability_preflight_ok(ctx)
    if not ok:
        return False, reason
    ok, reason = _autotune_not_running(ctx)
    if not ok:
        return False, reason
    return True, ""


def _poll_autotune(ctx: dict, timeout_s: float, poll_s: float = 5.0) -> Tuple[Any, Optional[float], str]:
    """Poll ``autotune_get_status()`` to ``done``/``aborted``, tracking the
    highest zone temperature seen so the 70C ceiling (plan section 6 rule
    8) can abort mid-run rather than only being checked after the fact."""
    srv = _srv(ctx)
    sleep = ctx.get("_sleep", time.sleep)
    now = ctx.get("_now", time.monotonic)
    deadline = now() + timeout_s
    max_temp: Optional[float] = None
    st = None
    while now() < deadline:
        st = srv._autotune.get_status()
        temps = _zone_temps(ctx)
        if temps:
            cur_max = max(temps.values())
            max_temp = cur_max if max_temp is None else max(max_temp, cur_max)
        if max_temp is not None and max_temp >= MAX_TEMP_LIMIT_C:
            _cleanup_autotune(ctx)
            return st, max_temp, ""
        if st.state_name in ("done", "aborted"):
            return st, max_temp, ""
        sleep(poll_s)
    return st, max_temp, f"did not reach done/aborted within {timeout_s:.0f}s"


_AT_SKIP_REASON = (
    "one-zone autotune start was removed (OLDTUNE, 2026-12-28): the firmware answers "
    "AUTOTUNE_CMD_START 'not supported'; start the all-zones autotune from the web page"
)


def _case_at_removed(ctx: dict) -> CaseResult:
    """AT-01..AT-05 started or depended on a one-zone step/relay autotune (AT-05 read
    the coupling matrix that run filled); that start and the matrix route no longer
    exist, so they report SKIP, never a pass."""
    return CaseResult(Verdict.SKIP, reason=_AT_SKIP_REASON)


_CASE_FUNCS = {
    "AT-01": _case_at_removed,
    "AT-02": _case_at_removed,
    "AT-03": _case_at_removed,
    "AT-04": _case_at_removed,
    "AT-05": _case_at_removed,
}
for _cid, _fn in _CASE_FUNCS.items():
    get_case(_cid).judge = _fn
