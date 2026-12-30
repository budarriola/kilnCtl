#!/usr/bin/env python3
"""Each uart_bridge_ext_post*_on_flash_worker() slot must have exactly ONE distinct posted function.

The slots in drivers/bridge/uart_bridge_ext.c latch the first function that posts and refuse every other one for the whole
boot (ONE-POSTER INVARIANT). A second poster silently never runs. This scans every call under firmware/KilnFW/App/drivers
(comments stripped) and fails if any slot has zero or more than one distinct function argument. Prototype and definition
lines (argument `void (*fn)(...)`) never match the call pattern.
"""
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent / "firmware" / "KilnFW" / "App" / "drivers"
CALL = re.compile(r"\buart_bridge_ext_post(\w*?)_on_flash_worker\s*\(\s*(\w+)\s*\)")
SLOTS = {"": "safety recapture", "_trace": "firing trace", "_witness": "zones witness flush"}


def strip_comments(text: str) -> str:
    text = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), text, flags=re.S)
    return re.sub(r"//[^\n]*", "", text)


def main() -> int:
    posters = {k: {} for k in SLOTS}
    for path in sorted(ROOT.rglob("*.c")):
        text = strip_comments(path.read_text(encoding="utf-8", errors="replace"))
        for m in CALL.finditer(text):
            slot, fn = m.group(1), m.group(2)
            if slot not in posters:
                print(f"FAIL: unknown post slot uart_bridge_ext_post{slot}_on_flash_worker in {path.name}")
                return 1
            posters[slot].setdefault(fn, []).append(path.name)
    bad = 0
    for slot, label in SLOTS.items():
        fns = posters[slot]
        if len(fns) != 1:
            bad += 1
            print(f"FAIL: slot '{label}' (uart_bridge_ext_post{slot}_on_flash_worker) has {len(fns)} distinct posters, "
                  f"expected exactly 1: {dict(fns)}")
        else:
            (fn, files), = fns.items()
            print(f"ok: {label}: {fn} ({', '.join(sorted(set(files)))})")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
