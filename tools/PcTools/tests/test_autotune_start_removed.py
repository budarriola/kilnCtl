"""OLDTUNE (owner 2026-12-28): the one-zone autotune start no longer exists.

Guards that the PC side did not regrow it, and that the firmware keeps the
UART number reserved (never reused) and answers it "not supported".
"""
from __future__ import annotations

import re
from pathlib import Path

from kilnctrl import devices, mcp_server, protocol
from _drivers_layout import resolve_driver_file

_REPO_ROOT = Path(__file__).resolve().parents[3]


def test_devices_has_no_autotune_start():
    assert not hasattr(devices, "autotune_start")
    assert "autotune_start" not in devices.__all__


def test_mcp_server_has_no_autotune_start_tool():
    assert not hasattr(mcp_server, "autotune_start")
    assert hasattr(mcp_server, "autotune_abort")


def test_protocol_old_run_constants_gone():
    for name in ("AUTOTUNE_RULES", "AUTOTUNE_METHOD_STEP", "AUTOTUNE_METHOD_RELAY",
                 "AUTOTUNE_RULE_TL", "AUTOTUNE_RULE_ZN"):
        assert not hasattr(protocol, name), name
    assert protocol.AUTOTUNE_CMD_START == 0x02  # number stays reserved


def test_firmware_keeps_start_reserved_and_answers_not_supported():
    hdr = resolve_driver_file(_REPO_ROOT, "uart_task_ids.h").read_text(encoding="utf-8", errors="replace")
    m = re.search(r"#define\s+AUTOTUNE_CMD_START\s+0x02u?\b[^\n]*reserved", hdr)
    assert m, "uart_task_ids.h must keep AUTOTUNE_CMD_START 0x02 marked reserved"
    src = resolve_driver_file(_REPO_ROOT, "uart_bridge_ext_autotune.c").read_text(encoding="utf-8", errors="replace")
    assert "not supported: start the all-zones autotune from the web page" in src
