#!/usr/bin/env python3
"""Pins the clock order in update_task.c's confirm check (update_task.c cannot be host-compiled).

The current snapshot is stamped by the ADC task, so it must be read BEFORE the clock: the age is then never
negative-wrapped (about 49 days). Required order inside the function that calls update_confirm_thermo_ok():
current_task_get_snapshot(, KILN_READ_ORDER_FENCE(), then to_ms_since_boot(get_absolute_time()).
"""
import pathlib
import re
import sys

src = pathlib.Path(__file__).resolve().parents[1] / "src" / "tasks" / "update_task.c"
text = src.read_text(encoding="utf-8", errors="replace")
use = text.find("update_confirm_thermo_ok(")
if use < 0:
    print("check_saftyfw_update_confirm_clock_order: FAIL -- update_confirm_thermo_ok( call not found")
    sys.exit(1)
start = text.rfind("\n{", 0, use)  # opening brace of the enclosing function
body = text[start:use]
m_cur = [m.start() for m in re.finditer(r"current_task_get_snapshot\(", body)]
m_fen = [m.start() for m in re.finditer(r"KILN_READ_ORDER_FENCE\(\)", body)]
m_clk = [m.start() for m in re.finditer(r"to_ms_since_boot\(\s*get_absolute_time\(\)\s*\)", body)]
if not (m_cur and m_fen and m_clk):
    print("check_saftyfw_update_confirm_clock_order: FAIL -- current read, fence or clock read missing in the confirm check")
    sys.exit(1)
if not (m_cur[0] < m_fen[0] < m_clk[0]):
    print("check_saftyfw_update_confirm_clock_order: FAIL -- order must be current read, fence, clock read")
    sys.exit(1)
print("check_saftyfw_update_confirm_clock_order: PASS")
