#!/usr/bin/env python3
"""Source-order check for the SaftyFW sensor_reverify latch wiring (400b385f5 review).

The behavioral tests (test_thermo_task_faults.c, test_link_task_fuzz.c) drive the
forced-reapply path of thermo_task and the three link_task config handlers. The live-config
mismatch re-assert in thermo_task.c is not reachable from the host harness, so this check pins
the source order for ALL call sites:
  1. every max31856_configure( call in tasks/thermo_task.c code is immediately preceded (the
     previous statement) by sensor_reverify_on_configure();  and there are >= 2 such calls;
  2. the on_sample feed is exactly sensor_reverify_on_sample(snap.valid && max31856_tc_type_verified());
  3. link_task.c's apply_config_volatile tc_type reapply block notes the latch BEFORE requesting
     the reapply.
Exit 0 ok, 1 fail.
"""
import re
import sys
from pathlib import Path

SRC = Path(__file__).resolve().parent.parent / "src" / "tasks"


def strip_comments(text):
    text = re.sub(r"/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m.group(0)), text, flags=re.S)
    return re.sub(r"//[^\n]*", lambda m: " " * len(m.group(0)), text)


def statements_before(code, pos):
    head = code[:pos].rstrip()
    # previous statement ends at the last ';' before pos; take the one before that.
    end = head.rfind(";")
    if end < 0:
        return ""
    prev_start = max(head.rfind(";", 0, end), head.rfind("{", 0, end), head.rfind("}", 0, end)) + 1
    return head[prev_start:end + 1].strip()


def main():
    fails = []
    thermo = strip_comments((SRC / "thermo_task.c").read_text(encoding="utf-8"))
    calls = [m.start() for m in re.finditer(r"\bmax31856_configure\s*\(", thermo)]
    # Ignore declarations/prototypes (none expected in the .c) -- all matches are calls.
    if len(calls) < 2:
        fails.append("thermo_task.c: expected >= 2 max31856_configure( call sites, found %d" % len(calls))
    for pos in calls:
        # the call may be prefixed with "(void)"
        before = thermo[:pos]
        before = re.sub(r"\(void\)\s*$", "", before)
        prev = statements_before(before + ";" if False else before, len(before))
        if "sensor_reverify_on_configure()" not in prev:
            line = thermo.count("\n", 0, pos) + 1
            fails.append("thermo_task.c:%d: max31856_configure( not immediately preceded by "
                         "sensor_reverify_on_configure();" % line)
    if not re.search(r"sensor_reverify_on_sample\(\s*snap\.valid\s*&&\s*max31856_tc_type_verified\(\)\s*\)\s*;", thermo):
        fails.append("thermo_task.c: sensor_reverify_on_sample( must be fed snap.valid && max31856_tc_type_verified()")

    link = strip_comments((SRC / "link_task.c").read_text(encoding="utf-8"))
    m = re.search(r"static void link_task_handle_apply_config_volatile\b.*?\n\}\n", link, flags=re.S)
    if not m:
        m = re.search(r"apply_config_volatile\"[^\n]*accepted \(volatile.*?\n\}\n", link, flags=re.S)
    body = m.group(0) if m else ""
    i_note = body.find("sensor_reverify_note()")
    i_req = body.find("thermo_task_request_tc_type_reapply()")
    if not body or i_note < 0 or i_req < 0 or i_note > i_req:
        fails.append("link_task.c: apply_config_volatile must call sensor_reverify_note() before "
                     "thermo_task_request_tc_type_reapply()")
    if "tc_type_reapply_policy_should_reapply" not in body:
        fails.append("link_task.c: apply_config_volatile reapply must stay gated by tc_type_reapply_policy_should_reapply")

    if fails:
        for f in fails:
            print("FAIL " + f)
        print("check_saftyfw_reverify_wiring: FAIL")
        return 1
    print("check_saftyfw_reverify_wiring: OK (%d configure sites, on_sample feed, volatile note order)" % len(calls))
    return 0


if __name__ == "__main__":
    sys.exit(main())
