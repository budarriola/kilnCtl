#!/usr/bin/env python3
"""ATSETTLE: run ownerkiln_rows.py with the ATSET lines kept in the log.
    python atsettle_rows.py <exe dir> <out dir> <mode> <bracket> <ct on|off> [--rows at,fire] [--zones N]
The prototype mode is the env KILN_ATSET_MODE (set here), KILN_ATSET_SLOPE / KILN_ATSET_OFF / KILN_ATSET_DBG pass through."""
import os, sys
HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, os.path.join(HERE, "..", "ownerkiln"))
import ownerkiln_rows as o
o.AT_KEEP = o.AT_KEEP[:-1] + "|ATSET)"
exe, out, mode, br, ct = sys.argv[1:6]
os.environ["KILN_ATSET_MODE"] = mode
rest = sys.argv[6:]
sys.argv = ["ownerkiln_rows.py", exe, "--out", out, "--bracket", br, "--ct", ct] + (rest if rest else ["--rows", "at,fire"])
o.main()
