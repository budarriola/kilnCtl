"""AT-* cases. AT-01..AT-05 started or depended on the one-zone step/relay autotune,
which was removed (OLDTUNE, 2026-12-28), so they report SKIP. What stays here are
the helpers other suites reuse (cases_ota): the autotune-not-running gate, the abort
cleanup, the relays-off read and the ramp-assist off/restore wrapper.
"""
from __future__ import annotations

from typing import Optional, Tuple

from .cases_heat import _srv
from .cases_web_rw import _get_json as _authed_get_json, _post_json as _authed_post_json
from .registry import CaseResult, Verdict, get_case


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
