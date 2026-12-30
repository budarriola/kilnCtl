#!/usr/bin/env python3
"""Regression test: neither stack-budget parser may attribute a disassembly
line past a function's real (`nm -S`/`objdump -t`) end to that function.

Context (2026-09-20): 924eeea2 fixed exactly this class of phantom call
edge in stack_budget_lib.py (the new address-keyed walker used by
check_all_task_stack_budgets.py) but explicitly left check_main_task_stack_
budget.py's own, older, name-keyed parse()/deepest() untouched -- and that
older pair is the one check_executor_task_stack_budget.py,
check_httpd_task_stack_budget.py, check_system_uart_bridge_stack_budget.py
and check_uart_log_bridge_stack_budget.py all actually import and call as
`base.parse`/`base.deepest`. A real instance reached HEAD:
`profile_executor_guard_zone_ramp_rate` (nm -S size 0x42, a 3-line leaf
float function) has ~4 KB of literal-pool/padding bytes between it and the
next real symbol; objdump captions those bytes under its name and decoded a
fabricated `call8 lfs_rename`, grafting the whole LittleFS rename/compact
chain onto profile_executor's call graph and failing
check_executor_task_stack_budget.py on a path the firmware never executes.

This test builds a tiny synthetic objdump transcript with exactly that
shape -- a 5-byte function followed by inter-function bytes objdump
capitons with the same name and decodes a call8 out of -- for BOTH parsers,
and asserts neither parser produces the phantom edge, while both still
correctly read the function's own (real, in-bounds) frame size.

Run standalone: `python test_stack_budget_symbol_bounds.py`. No ELF, no
Xtensa toolchain, and no network access are needed -- `subprocess.run` is
monkeypatched to return the canned transcript below instead of actually
invoking objdump.
"""

import os
import sys
import unittest
from unittest import mock

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import check_main_task_stack_budget as legacy  # noqa: E402
import stack_budget_lib as addr_keyed  # noqa: E402

# -- Synthetic transcript -----------------------------------------------
# tiny_fn: real body is 0x10..0x15 (size 0x05, entry frame 16 B). Bytes
# 0x15..0x20 belong to no function (a literal pool objdump nonetheless
# captions "tiny_fn" and decodes into a call8 targeting next_fn -- exactly
# the calc_content_width/profile_executor_guard_zone_ramp_rate shape).
# next_fn is a real, separate function at 0x00000200 that the phantom call
# happens to target, so a parser that fails to bound tiny_fn would report a
# call edge tiny_fn -> next_fn that must not exist.

OBJDUMP_T_STDOUT = (
    "00000010 g     F .flash.text\t00000005 tiny_fn\n"
    "00000200 g     F .flash.text\t00000004 next_fn\n"
)

OBJDUMP_D_STDOUT = """
Disassembly of section .flash.text:

00000010 <tiny_fn>:
10:\t006136        \tentry\ta1, 16
13:\tf01d          \tretw.n
15:\t00            \t.byte\t0x00
16:\t00            \t.byte\t0x00
17:\t00            \t.byte\t0x00
18:\t00            \t.byte\t0x00
19:\t00            \t.byte\t0x00
1a:\t002ce5        \tcall8\t00000200 <next_fn>
1d:\t00            \t.byte\t0x00
1e:\t00            \t.byte\t0x00
1f:\t00            \t.byte\t0x00

00000200 <next_fn>:
200:\t006236        \tentry\ta1, 32
203:\tf01d          \tretw.n
"""


def _fake_run(cmd, capture_output=True, text=True, check=False):
    assert capture_output and text
    if "-t" in cmd:
        stdout = OBJDUMP_T_STDOUT
    elif "-d" in cmd:
        stdout = OBJDUMP_D_STDOUT
    else:
        raise AssertionError(f"unexpected objdump invocation: {cmd}")
    return mock.Mock(returncode=0, stdout=stdout, stderr="")


class SymbolSizesTest(unittest.TestCase):
    def test_legacy_symbol_sizes(self):
        with mock.patch.object(legacy.subprocess, "run", side_effect=_fake_run):
            sizes = legacy.symbol_sizes("objdump", "fake.elf")
        self.assertEqual(sizes, {0x10: 0x05, 0x200: 0x04})

    def test_addr_keyed_symbol_sizes(self):
        with mock.patch.object(addr_keyed.subprocess, "run", side_effect=_fake_run):
            sizes = addr_keyed.symbol_sizes("objdump", "fake.elf")
        self.assertEqual(sizes, {0x10: 0x05, 0x200: 0x04})


class NoPhantomEdgePastSymbolEndTest(unittest.TestCase):
    """The actual regression: neither parser may credit tiny_fn with a call
    to next_fn, since that call8 line is decoded from bytes past tiny_fn's
    real (0x05-byte) extent."""

    def test_legacy_parser_stops_at_symbol_end(self):
        with mock.patch("os.path.getsize", return_value=len(OBJDUMP_D_STDOUT)), \
                mock.patch.object(legacy.subprocess, "run", side_effect=_fake_run):
            frames, calls = legacy.parse("objdump", "fake.elf")
        self.assertEqual(frames.get("tiny_fn"), 16, "tiny_fn's own in-bounds frame must still be read")
        self.assertEqual(
            calls.get("tiny_fn", set()), set(),
            "tiny_fn must not be credited with a call decoded from bytes past its real end "
            "(nm -S size 0x05) -- this is the profile_executor_guard_zone_ramp_rate/lfs_rename "
            "phantom edge class fixed by 924eeea2 for stack_budget_lib.py but reproduced here "
            "in this module's own separate parser.",
        )

    def test_addr_keyed_parser_stops_at_symbol_end(self):
        with mock.patch.object(addr_keyed.subprocess, "run", side_effect=_fake_run), \
                mock.patch("os.path.getsize", return_value=len(OBJDUMP_D_STDOUT)):
            parsed = addr_keyed.parse("objdump", "fake.elf")
        self.assertEqual(parsed.frames.get(0x10), 16)
        self.assertEqual(parsed.calls.get(0x10, set()), set())


# -- Long calls (l32r literal + callx) and DECLARED_EDGES ---------------
# 2026-10-09: a call8 reaches +-512 KB only; every farther flash call, and
# every call into IRAM/ROM, is `l32r aN,<literal> (<addr> <sym>)` + `callx8 aN`.
# Both parsers used to drop those edges. Synthetic snippets, no ELF needed.

LONGCALL_T = (
    "00000010 g     F .flash.text\t00000040 caller_fn\n"
    "00000200 g     F .flash.text\t00000004 far_fn\n"
    "00000300 g     F .flash.text\t00000004 other_fn\n"
)

LONGCALL_D = """
Disassembly of section .flash.text:

00000010 <caller_fn>:
10:\t006136        \tentry\ta1, 32
13:\tc90c81        \tl32r\ta8, 00000004 <caller_fn-0xc> (00000200 <far_fn>)
16:\t0008e0        \tcallx8\ta8
19:\tc90c81        \tl32r\ta9, 00000008 <caller_fn-0x8> (00000300 <other_fn>)
1c:\t001982        \tmovi\ta9, 1
1f:\t0009e0        \tcallx8\ta9
22:\tc90c81        \tl32r\ta10, 0000000c <caller_fn-0x4> (3fc9a8a0 <some_data>)
25:\t000ae0        \tcallx8\ta11
28:\tf01d          \tretw.n

00000200 <far_fn>:
200:\t006236        \tentry\ta1, 48
203:\tf01d          \tretw.n

00000300 <other_fn>:
300:\t006236        \tentry\ta1, 64
303:\tf01d          \tretw.n
"""


def _longcall_run(cmd, capture_output=True, text=True, check=False):
    return mock.Mock(returncode=0, stderr="",
                     stdout=LONGCALL_T if "-t" in cmd else LONGCALL_D)


class LongCallTrackerTest(unittest.TestCase):
    def test_pairs_l32r_with_callx(self):
        t = addr_keyed.LongCallTracker()
        self.assertIsNone(t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <far_fn>)"))
        self.assertEqual(t.feed("16:\t0008e0        \tcallx8\ta8"), ([(0x200, "far_fn")], False))

    def test_redefinition_drops_the_literal(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta9, 00000004 <x> (00000300 <other_fn>)")
        t.feed("1c:\t001982        \tmovi\ta9, 1")
        # Edge is KEPT (never hide one); the clobber only taints -> indirect.
        self.assertEqual(t.feed("1f:\t0009e0        \tcallx8\ta9"), ([(0x300, "other_fn")], True))

    def test_merge_keeps_both_literals(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <f>)")
        t.feed("16:\t000000        \tbnez\ta2, 20")
        t.feed("19:\tc90c81        \tl32r\ta8, 00000008 <x> (00000300 <g>)")
        self.assertEqual(t.feed("1c:\t0008e0        \tcallx8\ta8"),
                         ([(0x200, "f"), (0x300, "g")], False))

    def test_non_l32r_overwrite_between_loads_is_tainted(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <f>)")
        t.feed("16:\t001982        \tmovi\ta8, 1")
        t.feed("19:\tc90c81        \tl32r\ta8, 00000008 <x> (00000300 <g>)")
        self.assertEqual(t.feed("1c:\t0008e0        \tcallx8\ta8"),
                         ([(0x200, "f"), (0x300, "g")], True))

    def test_callx0_pairs_and_xsr_s32c1i_taint(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:	c90c81        	l32r	a8, 00000004 <x> (00000200 <far_fn>)")
        self.assertEqual(t.feed("16:	0008c0        	callx0	a8"), ([(0x200, "far_fn")], False))
        for op in ("xsr.sar	a8", "s32c1i	a8, a1, 4"):
            t.feed("13:	c90c81        	l32r	a8, 00000004 <x> (00000200 <far_fn>)")
            t.feed("14:	0008e0        	" + op)
            self.assertEqual(t.feed("16:	0008e0        	callx8	a8"), ([(0x200, "far_fn")], True), op)

    def test_store_does_not_drop_the_literal(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <far_fn>)")
        t.feed("14:\t0008e0        \ts32i\ta8, a1, 4")
        self.assertEqual(t.feed("16:\t0008e0        \tcallx8\ta8"), ([(0x200, "far_fn")], False))

    def test_reset_clears_state(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <far_fn>)")
        t.reset()
        self.assertIsNone(t.feed("16:\t0008e0        \tcallx8\ta8"))


class LongCallParseTest(unittest.TestCase):
    def test_addr_keyed_parser_resolves_long_call(self):
        with mock.patch.object(addr_keyed.subprocess, "run", side_effect=_longcall_run), \
                mock.patch("os.path.getsize", return_value=len(LONGCALL_D)):
            parsed = addr_keyed.parse("objdump", "fake.elf")
        self.assertEqual(parsed.calls[0x10], {0x200, 0x300}, "l32r+callx8 edge to far_fn must exist; the "
                         "movi-clobbered a9 keeps its other_fn edge (never hide one); the unpaired a11 adds none")
        total, _ = addr_keyed.deepest(0x10, parsed)
        self.assertEqual(total, 32 + 64)
        self.assertTrue(parsed.indirect[0x10], "the unresolved callx8 a11 is still indirect")

    def test_legacy_parser_resolves_long_call(self):
        with mock.patch.object(legacy.subprocess, "run", side_effect=_longcall_run), \
                mock.patch("os.path.getsize", return_value=len(LONGCALL_D)):
            frames, calls = legacy.parse("objdump", "fake.elf")
        self.assertEqual(calls["caller_fn"], {"far_fn", "other_fn"})
        self.assertEqual(legacy.deepest("caller_fn", frames, calls)[0], 32 + 64)


FILTER_D = """
Disassembly of section .flash.text:

00000010 <caller_fn>:
10:	006136        	entry	a1, 32
13:	c90c81        	l32r	a8, 00000004 <x> (00000200 <far_fn>)
16:	0008e0        	callx8	a8
19:	c90c81        	l32r	a9, 00000008 <x> (00000204 <far_fn+0x4>)
1c:	0009e0        	callx8	a9
1f:	c90c81        	l32r	a10, 0000000c <x> (40000400 <memcpy>)
22:	000ae0        	callx8	a10
25:	c90c81        	l32r	a11, 0000000c <x> (00000300 <cb_fn>)
28:	000be0        	callx0	a12
2b:	f01d          	retw.n

00000200 <far_fn>:
200:	006236        	entry	a1, 48
203:	f01d          	retw.n

00000300 <cb_fn>:
300:	006236        	entry	a1, 64
303:	f01d          	retw.n
"""


BND_D = '''
Disassembly of section .flash.text:

00000010 <caller_fn>:
10:	006136        	entry	a1, 32
13:	c90c81        	l32r	a9, 00000004 <x> (00000400 <_stext>)
16:	c90c81        	l32r	a9, 00000008 <x> (00000200 <far_fn>)
19:	0009e0        	callx8	a9
1c:	f01d          	retw.n

00000200 <far_fn>:
200:	006236        	entry	a1, 48
203:	f01d          	retw.n

00000400 <_stext>:
400:	1ac936        	entry	a9, 0xd60
'''
# _stext is a zero-size NOTYPE label (no type flag); the others are real functions.
BND_T = (
    "00000010 g     F .flash.text\t00000020 caller_fn\n"
    "00000200 g     F .flash.text\t00000010 far_fn\n"
    "00000400 g       .flash.text\t00000000 _stext\n"
)


class LongCallFilterTest(unittest.TestCase):
    def _run(self, **kw):
        return mock.Mock(returncode=0, stderr="", stdout="")

    def _parse(self, mod, text, symtab=""):
        def run(cmd, capture_output=True, text_=True, check=False, **k):
            return mock.Mock(returncode=0, stderr="", stdout=symtab if "-t" in cmd else text)
        with mock.patch.object(mod.subprocess, "run", side_effect=run),                 mock.patch("os.path.getsize", return_value=len(text)):
            return mod.parse("objdump", "fake.elf")

    def test_legacy_rejects_offset_caption_and_keeps_entry_edges(self):
        frames, calls = self._parse(legacy, FILTER_D)
        self.assertIn("far_fn", calls["caller_fn"])           # exact entry 0x200
        self.assertNotIn("memcpy", calls["caller_fn"])        # not a function in this image
        # F7: the +0x4 caption must not be credited to far_fn on its own
        d = FILTER_D.replace("(00000200 <far_fn>)", "(00000204 <far_fn+0x4>)")
        _f, c2 = self._parse(legacy, d)
        self.assertNotIn("far_fn", c2["caller_fn"])

    def test_addr_keyed_literal_must_be_function_entry_and_rom_is_flagged(self):
        parsed = self._parse(addr_keyed, FILTER_D)
        self.assertEqual(parsed.calls[0x10], {0x200})          # F8: 0x204 / 0x40000400 not edges
        self.assertEqual(addr_keyed.bodyless_calls(0x10, parsed), ["memcpy"])   # F3
        self.assertNotIn(0x300, parsed.calls[0x10])            # cb_fn literal: never called via a reg
        self.assertTrue(parsed.indirect[0x10])                 # callx0 a12 is indirect (F5)

    def test_linker_boundary_literal_is_not_a_call_edge(self):
        # 2026-10-14 (XIP): an l32r of the _stext section bound later paired with
        # a callx must not become an edge into the literal pool objdump decodes
        # as a huge-frame `entry` at _stext.
        bnd = BND_D
        parsed = self._parse(addr_keyed, bnd, BND_T)
        self.assertNotIn(0x400, parsed.calls[0x10])
        self.assertIn(0x200, parsed.calls[0x10])
        self.assertNotIn(0x400, parsed.frames)                 # no frame from the marker either

    def test_unnamed_zero_size_notype_marker_is_not_a_call_edge(self):
        # REVIEW_XIPLAND LOW-1: the filter is keyed on the symbol TYPE (zero-size NOTYPE, no
        # FUNC symbol at the address), not on a name list: a name no list ever heard of works too.
        bnd = BND_D.replace("_stext", "_some_future_section_bound")
        parsed = self._parse(addr_keyed, bnd, BND_T.replace("_stext", "_some_future_section_bound"))
        self.assertNotIn(0x400, parsed.calls[0x10])
        self.assertNotIn(0x400, parsed.frames)
        self.assertIn(0x200, parsed.calls[0x10])
        self.assertFalse(parsed.indirect[0x10])                # dropped as a bound, not as an unresolved call

    def test_func_symbol_at_the_same_address_keeps_the_entry_walkable(self):
        # A hand-written assembly entry (FUNC, even size 0) sharing the address is a real target.
        t = BND_T + "00000400 g     F .flash.text\t00000000 asm_entry\n"
        parsed = self._parse(addr_keyed, BND_D, t)
        self.assertIn(0x400, parsed.frames)

    def test_non_entry_long_call_target_marks_caller_indirect(self):
        # Review L1: callx8 to far_fn+0x4 (not an entry) must not be silently dropped.
        # callers with ONLY the non-entry call and no other indirect: isolate it
        iso = '''
Disassembly of section .flash.text:

00000010 <caller_fn>:
10:	006136        	entry	a1, 32
13:	c90c81        	l32r	a9, 00000008 <x> (00000204 <far_fn+0x4>)
1c:	0009e0        	callx8	a9
1f:	f01d          	retw.n

00000200 <far_fn>:
200:	006236        	entry	a1, 48
203:	f01d          	retw.n
'''
        parsed = self._parse(addr_keyed, iso)
        self.assertEqual(parsed.calls[0x10], set())
        self.assertTrue(parsed.indirect[0x10])

    def test_worker_only_edge_dropped_outside_worker_root(self):
        p = addr_keyed.ParsedElf({1: 8, 2: 8}, {1: {2}, 2: set()}, {1: "nvs_save", 2: "zones_autosave_job"},
                                 {"nvs_save": [1], "zones_autosave_job": [2]}, {1: False, 2: False})
        v = addr_keyed.drop_worker_only_edges(p, lambda n: p.name_addrs[n][0])
        self.assertEqual(v.calls[1], set())
        self.assertEqual(p.calls[1], {2})                      # original untouched (worker row re-adds)
        d = FILTER_D + """
00000400 <nvs_save>:
400:	006236        	entry	a1, 16
403:	000000        	call8	00000500 <zones_autosave_job>
406:	000000        	call8	00000200 <far_fn>
409:	f01d          	retw.n

00000500 <zones_autosave_job>:
500:	006236        	entry	a1, 16
503:	f01d          	retw.n
"""
        _f, c = self._parse(legacy, d)
        self.assertEqual(c["nvs_save"], {"far_fn"})
        # legacy parse applies the same table
        self.assertEqual(legacy.stack_budget_common.lib.WORKER_ONLY_EDGES,
                         {"nvs_save": ["zones_autosave_job"]})


class LegacyDroppedLongCallIndeterminateTest(unittest.TestCase):
    """Review S3: a non-entry long-call literal is dropped as an edge, but the
    legacy main/executor/httpd checks must say so (INDETERMINATE), not stay silent."""

    D = LONGCALL_D.replace("callx8	a11", "callx8	a10")

    def _run(self, cmd, capture_output=True, text=True, check=False):
        return mock.Mock(returncode=0, stderr="", stdout=LONGCALL_T if "-t" in cmd else self.D)

    def _parse(self):
        with mock.patch("os.path.getsize", return_value=len(self.D)),                 mock.patch.object(legacy.subprocess, "run", side_effect=self._run):
            return legacy.parse_ex("objdump", "fake.elf")

    def test_dropped_literal_recorded_and_edge_not_added(self):
        frames, calls, dropped = self._parse()
        self.assertIn("some_data", dropped.get("caller_fn", set()))
        self.assertNotIn("some_data", calls["caller_fn"])
        self.assertIn("far_fn", calls["caller_fn"])

    def test_note_printed_only_when_reachable(self):
        import io, contextlib
        frames, calls, dropped = self._parse()
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            hit = legacy.indeterminate_note("t", ["caller_fn"], frames, calls, dropped)
        self.assertEqual(hit, ["caller_fn"])
        self.assertIn("INDETERMINATE", buf.getvalue())
        buf = io.StringIO()
        with contextlib.redirect_stdout(buf):
            hit = legacy.indeterminate_note("t", ["far_fn"], frames, calls, dropped)
        self.assertEqual(hit, [])
        self.assertEqual(buf.getvalue(), "")


class DeclaredEdgesTest(unittest.TestCase):
    SITE = ("        if (uart_bridge_ext_is_on_flash_worker()) {\n"
            "            void (*volatile job)(void *arg) = zones_autosave_job;\n"
            "            job((void *)xTaskGetCurrentTaskHandle());\n")

    def test_present_site_passes(self):
        import check_all_task_stack_budgets as c
        self.assertEqual(c.declared_edge_violations(read=lambda rel: self.SITE), [])

    def test_missing_site_fails(self):
        import check_all_task_stack_budgets as c
        errs = c.declared_edge_violations(read=lambda rel: "zones_autosave_job(arg);\n")
        self.assertEqual(len(errs), 1)
        self.assertIn("nvs_save->zones_autosave_job", errs[0])

    def test_declared_edge_is_added_to_the_view_only(self):
        import check_all_task_stack_budgets as c
        parsed = addr_keyed.ParsedElf({1: 8, 2: 16}, {1: set(), 2: set()}, {1: "nvs_save", 2: "zones_autosave_job"},
                                      {"nvs_save": [1], "zones_autosave_job": [2]}, {1: True, 2: False})
        view = c.apply_declared_edges(parsed, lambda n: parsed.name_addrs[n][0])
        self.assertEqual(addr_keyed.deepest(1, view)[0], 24)
        self.assertEqual(addr_keyed.deepest(1, parsed)[0], 8, "the shared parse must stay untouched")


def _ln(off, size, mnem):
    """One objdump line at 0x42170000+off; `size` bytes in the raw-bytes column."""
    return f"{0x42170000 + off:08x}:\t{'00' * size:<14}\t{mnem}"


def _hdr(off, name):
    return f"{0x42170000 + off:08x} <{name}>:"


def _tgt(off):
    return f"{0x42170000 + off:08x}"


class MisalignedAfterTransferTest(unittest.TestCase):
    """2026-12-16: pad bytes inside a function after an unconditional `j` made objdump's sweep
    misaligned, so real code at the `j` target showed as garbage and a fabricated
    `call12 uart_protocol_rx_task` was charged (mbedtls_ecp_group_load). preprocess() re-decodes
    from the mid-instruction branch target. A wrong splice DROPS live code, so every guard has a
    test built so that ONLY that guard rejects the splice (removing one guard must fail one test).
    Layout used by the fixtures: function f at 0x100; `j` at 0x105 targets t; the sweep is
    misaligned there; the aligned decode from t is in `redecode[t]`."""

    def _run(self, sweep, redecode):
        def fake(cmd, **kw):
            start = next(c for c in cmd if c.startswith("--start-address="))
            t = int(start.split("=")[1], 16) - 0x42170000
            body = redecode.get(t)
            return mock.Mock(returncode=0, stdout="\n".join(body) if body else "")
        with mock.patch.object(addr_keyed.subprocess, "run", side_effect=fake):
            return addr_keyed.preprocess("objdump", "nonexistent.elf", "\n".join(sweep))

    def _head(self, tgt_off):
        return [_hdr(0x100, "f"), _ln(0x100, 3, "entry\ta1, 32"), _ln(0x103, 2, "mov.n\ta2, a10"),
                _ln(0x105, 3, f"j\t{_tgt(tgt_off)} <f+0x1>")]

    # ---- the real shape (mbedtls_ecp_group_load): garbage call12 after j, real code at t ----
    def test_misaligned_target_is_realigned(self):
        sweep = self._head(0x109) + [
            _ln(0x108, 3, "call12\t421017a0 <uart_protocol_rx_task>"),
            _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n")]
        redecode = {0x109: [_ln(0x109, 2, "mov.n\ta2, a3"), _ln(0x10b, 3, "call8\t4215fd04 <real_callee>"),
                            _ln(0x10e, 2, "retw.n")]}
        out = self._run(sweep, redecode)
        self.assertNotIn("uart_protocol_rx_task", out)
        self.assertIn("mov.n\ta2, a3", out)
        self.assertIn("entry", out)

    def test_pad_over_3_bytes_is_not_spliced(self):   # pad (a); models __dtoa_engine 0x421b56dc
        sweep = self._head(0x10d) + [
            _ln(0x108, 2, "mov.n\ta4, a5"), _ln(0x10a, 2, "mov.n\ta6, a7"),
            _ln(0x10c, 3, "or\ta1, a1, a1"), _ln(0x10f, 1, "nop"), _ln(0x110, 3, "retw")]
        redecode = {0x10d: [_ln(0x10d, 3, "call8\t4215fd04 <real_callee>"), _ln(0x110, 3, "retw")]}
        out = self._run(sweep, redecode)
        self.assertIn("mov.n\ta4, a5", out)          # the live body between the j and t survives
        self.assertNotIn("real_callee", out)

    def test_redecode_back_branch_into_gap_blocks_splice(self):   # rdbr (b); models hostap_recv_mgmt
        sweep = self._head(0x10a) + [
            _ln(0x108, 3, "mov.n\ta4, a5"), _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n")]
        redecode = {0x10a: [_ln(0x10a, 1, f"bnez\ta2, {_tgt(0x109)} <f+0x9>"),
                            _ln(0x10b, 3, "nop")]}
        out = self._run(sweep, redecode)
        self.assertIn("mov.n\ta4, a5", out)
        self.assertNotIn(f"bnez\ta2, {_tgt(0x109)}", out)

    def test_garbage_redecode_from_bogus_target_is_refused(self):   # garbage (c); models lmacProcessTxError 0x421969df
        sweep = self._head(0x109) + [
            _ln(0x108, 3, "movi\ta12, 192"), _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n")]
        redecode = {0x109: [_ln(0x109, 1, ".byte\t0x3"), _ln(0x10a, 1, "nop"),
                            _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n")]}
        out = self._run(sweep, redecode)
        self.assertIn("movi\ta12, 192", out)
        self.assertNotIn(".byte\t0x3", out)

    def test_pad_after_transfer_in_redecode_is_not_garbage(self):   # sta_new_state 0x4218afd0
        sweep = self._head(0x109) + [
            _ln(0x108, 3, "slli\ta1, a0, 16"), _ln(0x10b, 4, "nop"), _ln(0x10f, 2, "retw.n")]
        redecode = {0x109: [_ln(0x109, 3, "call8\t4215fd04 <real_callee>"),
                            _ln(0x10c, 2, "retw.n"), _ln(0x10e, 1, ".byte\t00"),
                            _ln(0x10f, 2, "retw.n")]}
        # the `.byte 00` is alignment pad AFTER the transfer: not garbage, the real call is kept
        self.assertIn("real_callee", self._run(sweep, redecode))

    def test_span_over_16_lines_is_refused(self):   # span
        sweep = self._head(0x109)
        sweep += [_ln(0x108 + 2 * i, 2, "mov.n\ta4, a5") for i in range(20)]
        sweep += [_ln(0x108 + 40, 3, "retw")]
        redecode = {0x109: [_ln(0x109 + 2 * i, 2, "mov.n\ta6, a7") for i in range(19)]
                    + [_ln(0x109 + 38, 3, "nop"), _ln(0x108 + 40 + 3, 3, "retw")]}
        # the odd-address decode only resyncs with the sweep (even) after 19 lines
        sweep.append(_ln(0x108 + 43, 3, "retw"))
        out = self._run(sweep, redecode)
        self.assertNotIn("mov.n\ta6, a7", out)

    def test_span_crossing_function_header_is_refused(self):   # header
        sweep = self._head(0x109) + [
            _ln(0x108, 3, "mov.n\ta4, a5"), _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n"),
            _hdr(0x110, "g"), _ln(0x110, 3, "entry\ta1, 32"), _ln(0x113, 3, "retw")]
        # the only resync with the sweep is AFTER the header (0x110): avoid 0x10b / 0x10e
        redecode = {0x109: [_ln(0x109, 3, "mov.n\ta6, a7"), _ln(0x10c, 1, "nop"),
                            _ln(0x10d, 3, "nop"), _ln(0x110, 3, "entry\ta1, 32")]}
        out = self._run(sweep, redecode)
        self.assertIn("<g>:", out)
        self.assertNotIn("mov.n\ta6, a7", out)

    def test_sweep_branch_into_span_is_refused(self):   # tgt (span lines that a real branch targets are live)
        sweep = [_hdr(0x100, "f"), _ln(0x100, 3, "entry\ta1, 32"),
                 _ln(0x103, 2, f"bnez.n\ta2, {_tgt(0x10b)} <f+0xb>"),
                 _ln(0x105, 3, f"j\t{_tgt(0x109)} <f+0x9>"),
                 _ln(0x108, 3, "mov.n\ta4, a5"), _ln(0x10b, 3, "or\ta1, a1, a1"),
                 _ln(0x10e, 3, "retw")]
        redecode = {0x109: [_ln(0x109, 3, "call8\t4215fd04 <real_callee>"),
                            _ln(0x10c, 2, "mov.n\ta6, a7"), _ln(0x10e, 3, "retw")]}
        out = self._run(sweep, redecode)
        self.assertIn("or\ta1, a1, a1", out)
        self.assertNotIn("real_callee", out)

    def test_branch_decoded_from_replaced_garbage_cannot_vouch_for_a_target(self):   # source (d)
        sweep = self._head(0x109) + [
            _ln(0x108, 3, f"bnez\ta2, {_tgt(0x11c)} <f+0x1c>"),   # garbage branch, inside span 1
            _ln(0x10b, 3, "nop"), _ln(0x10e, 3, "nop"), _ln(0x111, 3, "nop"), _ln(0x114, 2, "nop"),
            _ln(0x116, 2, "nop"),
            _ln(0x118, 3, f"j\t{_tgt(0x130)} <f+0x30>"),
            _ln(0x11b, 3, "or\ta1, a1, a1"), _ln(0x11e, 3, "retw")]
        redecode = {0x109: [_ln(0x109, 2, "mov.n\ta2, a3"), _ln(0x10b, 3, "nop")],
                    0x11c: [_ln(0x11c, 2, "mov.n\ta6, a7"), _ln(0x11e, 3, "retw")]}
        out = self._run(sweep, redecode)
        self.assertIn("mov.n\ta2, a3", out)            # span 1 (real j target) is accepted
        self.assertIn("or\ta1, a1, a1", out)           # span 2 (target only from garbage) is not
        self.assertNotIn("mov.n\ta6, a7", out)

    def test_jump_table_function_is_exempt(self):   # jx
        sweep = self._head(0x109) + [
            _ln(0x108, 3, "call12\t421017a0 <uart_protocol_rx_task>"),
            _ln(0x10b, 3, "nop"), _ln(0x10e, 2, "retw.n")]
        sweep[2] = _ln(0x103, 2, "jx\ta2")
        redecode = {0x109: [_ln(0x109, 2, "mov.n\ta2, a3"), _ln(0x10b, 3, "nop")]}
        self.assertIn("uart_protocol_rx_task", self._run(sweep, redecode))

    def test_splice_ends_at_first_transfer_of_redecode(self):   # end; reviewer's hole case
        # real: j 0x108 | pad | 0x108 bnez a2,0x110 ; 0x10b j 0x120 | pad | 0x110 call8 (live,
        # reached only from the bnez inside the re-decode). The re-decode misaligns after its j.
        sweep = [_hdr(0x100, "f"), _ln(0x100, 3, "entry\ta1, 32"),
                 _ln(0x103, 3, f"j\t{_tgt(0x108)} <f+0x8>"),
                 _ln(0x106, 3, "l32i\ta0, a0, 0"), _ln(0x109, 3, "mov\ta3, a4"),
                 _ln(0x10c, 3, "or\ta5, a5, a5"), _ln(0x10f, 1, "nop"),
                 _ln(0x110, 3, "call8\t4215fd04 <real_callee>"),
                 _ln(0x113, 3, f"j\t{_tgt(0x108)} <f+0x8>"), _ln(0x116, 2, "retw.n")]
        redecode = {0x108: [_ln(0x108, 3, f"bnez\ta2, {_tgt(0x110)} <f+0x10>"),
                            _ln(0x10b, 3, f"j\t{_tgt(0x120)} <f+0x20>"),
                            _ln(0x10e, 3, "l32r\ta9, 42000000"), _ln(0x111, 2, "mov.n\ta1, a1"),
                            _ln(0x113, 3, f"j\t{_tgt(0x108)} <f+0x8>"), _ln(0x116, 2, "retw.n")]}
        out = self._run(sweep, redecode)
        self.assertIn("real_callee", out)
        self.assertIn("bnez\ta2", out)          # the re-decoded head was still spliced in

    def test_preprocess_result_is_cached_per_elf_mtime_size(self):
        import tempfile
        with tempfile.TemporaryDirectory() as d:
            elf = os.path.join(d, "x.elf")
            with open(elf, "wb") as f:
                f.write(b"abc")
            calls = []

            def once(o, e, t):
                calls.append(1)
                return t + "!", False
            with mock.patch.object(addr_keyed, "_realign_once", side_effect=once):
                self.assertEqual(addr_keyed.preprocess("objdump", elf, "x"), "x!")
                self.assertEqual(addr_keyed.preprocess("objdump", elf, "x"), "x!")
                self.assertEqual(len(calls), 1, "second call must come from the cache")
                self.assertEqual(addr_keyed.preprocess("objdump", elf, "y"), "y!")
                self.assertEqual(len(calls), 2, "different objdump text must not hit the cache")
                with open(elf, "ab") as f:
                    f.write(b"d")   # size/mtime change invalidates
                addr_keyed.preprocess("objdump", elf, "y")
                self.assertEqual(len(calls), 3)

    def test_unstable_realignment_is_an_error(self):
        with mock.patch.object(addr_keyed, "_realign_once", side_effect=lambda o, e, t: (t, True)):
            with self.assertRaises(addr_keyed.ElfParseError):
                addr_keyed.preprocess("objdump", "nonexistent.elf", "x")


class FloatLiteralIsNotACallEdgeTest(unittest.TestCase):
    """l32r of a float constant equal to a function address (96.0f == 0x42c00000-style) feeding
    `wfr` is data. A later callx of the same register after a fresh l32r still resolves."""

    def test_wfr_consumed_literal_is_dropped(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <far_fn>)")
        t.feed("16:\tfa2850        \twfr\tf2, a8")
        self.assertIsNone(t.feed("19:\t0008e0        \tcallx8\ta8"))

    def test_wfr_then_real_reload_keeps_real_edge(self):
        t = addr_keyed.LongCallTracker()
        t.feed("13:\tc90c81        \tl32r\ta8, 00000004 <x> (00000200 <far_fn>)")
        t.feed("16:\tfa2850        \twfr\tf2, a8")
        t.feed("19:\tc90c81        \tl32r\ta8, 00000008 <x> (00000300 <other_fn>)")
        self.assertEqual(t.feed("1c:\t0008e0        \tcallx8\ta8"), ([(0x300, "other_fn")], False))


if __name__ == "__main__":
    unittest.main()
