"""Python port of ``firmware/KilnFW/App/drivers/control/cone_table.c``/``.h``
(commit d01dfe9).

MIRROR DISCIPLINE: this module must reproduce the C implementation's table values and
``cone_table_cone_for_temp_c`` EXACTLY; tests/test_cone_table.py pins both against cone_table.c.

PRECISION NOTE: the C implementation uses ``float`` (32-bit); this port uses
Python's native ``float`` (64-bit/double) throughout, since there is no C
compiler available in this environment to build a byte-exact float32
reference and 64-bit arithmetic is the natural choice for a Python model
that will itself be compared against noisy simulated/measured data at a much
coarser tolerance than float32-vs-float64 rounding. This is a known,
documented divergence from the C build, not an oversight: the two should
agree to several significant figures (float32 has ~7 decimal digits of
precision) but not bit-for-bit. ``tests/test_cone_table.py`` pins values
computed independently (not by importing this module's own helpers), so a
*structural* divergence -- a wrong table entry -- is caught; float32-vs-float64 rounding is not something a test
at that tolerance would catch, nor is it the kind of divergence that would
make the simulator's conclusions wrong.

No FreeRTOS/ESP-IDF equivalent here obviously -- pure data plus pure math,
matching the C module's own "no I/O, no globals, no dynamic allocation"
discipline in spirit (this module has no mutable state either).
"""
from __future__ import annotations

import math
from typing import List, Tuple

# ---------------------------------------------------------------------------
# Constants -- verbatim from cone_table.c
# ---------------------------------------------------------------------------


# Orton self-supporting cone equivalents at 108 F/hr (60 C/hr), converted to
# Celsius -- verbatim transcription of cone_table.c's s_cones[] (cone 022
# .. cone 14 plus the two half-cones 05.5 and 5.5, labelled "05HALF" and
# "5HALF" to match the C table, CONE_TABLE_COUNT == 38). Spacing is
# intentionally non-uniform; do not smooth or re-round these.
CONE_TABLE: List[Tuple[str, float]] = [
    ("022", 586.1), ("021", 600.0), ("020", 626.1), ("019", 677.8),
    ("018", 715.0), ("017", 737.8), ("016", 772.2), ("015", 791.1),
    ("014", 807.2), ("013", 837.2), ("012", 861.1), ("011", 875.0),
    ("010", 902.8), ("09", 920.0), ("08", 942.2), ("07", 976.1),
    ("06", 997.8), ("05HALF", 1015.0), ("05", 1031.1), ("04", 1062.8),
    ("03", 1086.1), ("02", 1102.2), ("01", 1118.9), ("1", 1137.2),
    ("2", 1142.2), ("3", 1152.2), ("4", 1162.2), ("5", 1186.1),
    ("5HALF", 1203.0), ("6", 1222.2), ("7", 1238.9), ("8", 1248.9),
    ("9", 1260.0), ("10", 1285.0), ("11", 1293.9), ("12", 1306.1),
    ("13", 1331.1), ("14", 1365.0),
]

CONE_TABLE_COUNT = len(CONE_TABLE)
assert CONE_TABLE_COUNT == 38, "cone_table.c documents CONE_TABLE_COUNT == 38"


class ConeTableError(ValueError):
    """Raised for the same failure modes ``cone_table_status_t`` reports in
    C (out-of-range low/high, invalid input) -- Python raises rather than
    returning a status enum, but every raise site below is commented with
    the C status code it mirrors."""


def cone_for_temp_c(temp_c: float) -> int:
    """Mirrors ``cone_table_cone_for_temp_c``: hottest cone whose equivalent
    temperature is <= temp_c. Above the highest cone is NOT an error (clamps
    to the last index); below the lowest cone raises (CONE_TABLE_ERR_OUT_OF_
    RANGE_LOW)."""
    if not math.isfinite(temp_c):
        raise ConeTableError("invalid_input")  # CONE_TABLE_ERR_INVALID_INPUT
    if temp_c < CONE_TABLE[0][1]:
        raise ConeTableError("out_of_range_low")  # CONE_TABLE_ERR_OUT_OF_RANGE_LOW
    for i in range(CONE_TABLE_COUNT - 1, -1, -1):
        if temp_c >= CONE_TABLE[i][1]:
            return i
    raise ConeTableError("out_of_range_low")  # unreachable, kept for parity with the C guard
