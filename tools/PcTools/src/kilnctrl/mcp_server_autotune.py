"""AUTOTUNE tools (task 10).

Part of the mcp_server.py split (pure refactor) -- moved verbatim, no
logic changes. See mcp_server.py's module docstring for the overall map.
"""
from __future__ import annotations

import asyncio
import dataclasses
import functools
import glob
import json
import math
import logging
import os
import subprocess
import sys
import threading
import time
from collections import deque
from typing import Any, Callable, Optional

from . import actions, config_presets, debug_probe, devices, mcp_facade, openocd_util, pico_gpio_probe, safety_cfg_http_client, settings, stale_check, ui_test_runner, wifi_credentials, zones_http_client
from .autotune import AutotuneClient, AutotuneQueryError
from .control import ControlClient, ControlQueryError
from .device_log import LogClient
from .devices import LogLine
from .display import BlitError, DisplayClient, DisplayQueryError
from .touch import TouchClient, TouchQueryError
from .ui_test_client import UiTestClient, UiTestQueryError
from .web_ui_client import WebUiClient
from .info import InfoClient, InfoQueryError
from .system import SystemClient, SystemQueryError
from .io_expander import IoClient, IoQueryError
from .link_hub import get_shared_link
from .profiles import ProfilesClient, ProfilesQueryError
from .protocol import (
    FACTORY_RESET_SCOPE_KILN,
    PROFILES_SAVE_ID_NEW,
    profile_id_is_builtin,
    THERMO_CHANNEL_ALL,
    UART_TASK_ID_SAFETY,
    UART_TASK_ID_SYSTEM,
    WIFI_MODE_AP,
    WIFI_MODE_HOME,
    Device,
    Frame,
    FrameError,
    LogLevel,
    MsgType,
    unstuff,
)
from . import ota_http_client as ota_http
from . import probe
from .probe import ProbeClient, ProbeQueryError
from .wifi_uart import WifiUartClient, WifiUartQueryError
from .safety import SafetyClient, SafetyQueryError
from .serial_link import list_ports, recommend_port
from .session_log import SessionLogger
from .thermo import ThermoClient, ThermoQueryError

from . import mcp_server_core as _core


# ---------------------------------------------------------------------------
# AUTOTUNE (task 10) -- PID autotune, mirrors dashboard_http.c's /api/autotune*
# ---------------------------------------------------------------------------
@_core._tool()
def autotune_get_status() -> str:
    """Read the all-zones autotune run's current state and proposed gains."""
    try:
        st = _srv._autotune.get_status()
    except AutotuneQueryError as exc:
        return f"error: {exc}"
    return (
        f"state={st.state_name} method={st.method} zone={st.zone} "
        f"elapsed={st.elapsed_s}s samples={st.sample_count} "
        f"actual={st.actual_c:.1f}C{'(valid)' if st.actual_valid else '(invalid)'} "
        f"duty={st.duty:.2f} model_valid={st.model_valid} model_settled={st.model_settled} "
        f"proposed_gains={st.proposed_gains} relay_valid={st.relay_valid}"
        + (f" abort_reason={st.abort_reason!r}" if st.abort_reason else "")
    )


@_core._tool()
def autotune_abort() -> str:
    """Abort the running autotune."""
    try:
        result = _srv._autotune.abort()
    except AutotuneQueryError as exc:
        return f"error: {exc}"
    if result.ok:
        return "ok - aborted"
    detail = f": {result.reason}" if result.reason else ""
    return f"refused - nothing running to abort{detail}"


# Bound last, on purpose: tool bodies read `_srv` only at call time, and importing the
# aggregate any earlier would let it star-import this module half-initialised
# when this module is imported first (see mcp_server_core.py).
from . import mcp_server as _srv  # noqa: E402
