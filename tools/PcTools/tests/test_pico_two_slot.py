#!/usr/bin/env python3
"""pico_install_two_slot / debug_program flat-image refusal, against a fake
OpenOCD backend and synthetic ELFs. No board, no OpenOCD.

Run: tools\\PcTools\\.venv\\Scripts\\python.exe -m pytest tools/PcTools/tests/test_pico_two_slot.py -q
"""
from __future__ import annotations

import os
import struct
import sys
import tempfile
import unittest
import unittest.mock as um

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))

from kilnctrl import debug_probe, mcp_server_debug as md, pico_image_freshness as pif, pico_two_slot as p2  # noqa: E402


def identity(commit: str, dirty: bool = False) -> bytes:
    c = commit.encode("ascii")
    return struct.pack(pif._STRUCT_FMT, pif.MAGIC0, pif.MAGIC1, pif.RECORD_VERSION, int(dirty), len(c),
                       c.ljust(pif.COMMIT_MAX, b"\0"), 1, 1, pif.MAGIC_END)


def make_elf(path: str, paddr: int, size: int, commit: "str | None" = None, dirty: bool = False) -> bytes:
    payload = bytearray(struct.pack("<I", 0x20042000 ^ (paddr & 0xFFFF)) + bytes(range(1, 256)) * 2)
    payload = bytearray((bytes(payload) * (size // len(payload) + 1))[:size])
    if commit is not None:
        payload[64:64 + pif.RECORD_SIZE] = identity(commit, dirty)
    ehdr = bytearray(52)
    ehdr[:4] = b"\x7fELF"
    ehdr[4], ehdr[5] = 1, 1
    struct.pack_into("<I", ehdr, 0x1C, 52)
    struct.pack_into("<HH", ehdr, 0x2A, 32, 1)
    ph = struct.pack("<8I", 1, 84, paddr, paddr, size, size, 5, 4)
    with open(path, "wb") as fh:
        fh.write(bytes(ehdr) + ph.ljust(32) + bytes(payload))
    return bytes(payload)


class FakeBackend:
    """Fake flash: program() copies the ELF's segment into a dict; read_memory() serves it."""

    def __init__(self, corrupt_addr=None, metadata=0xFFFFFFFF, config_changes_on=None, fail_program=None,
                 backup=0xFFFFFFFF, can_erase=True):
        self.mem = {p2.CONFIG_ADDR + 4 * i: 0xC0DE0000 + i for i in range(p2.CONFIG_WORDS)}
        self.mem.update({p2.CONFIG_B_ADDR + 4 * i: 0xB0DE0000 + i for i in range(p2.CONFIG_WORDS)})
        self.mem[p2.METADATA_ADDR] = metadata
        self.mem[p2.METADATA_BACKUP_ADDR] = backup
        if not can_erase:
            self.__class__ = NoEraseBackend
        self.calls = []
        self.corrupt_addr = corrupt_addr
        self.config_changes_on = config_changes_on
        self.fail_program = fail_program

    def program(self, peer, elf):
        self.calls.append(("program", os.path.basename(elf)))
        if self.fail_program == os.path.basename(elf):
            return False, "openocd boom"
        for seg in p2.load_flash_segments(elf):
            for i in range(0, len(seg.data) - 3, 4):
                self.mem[seg.paddr + i] = struct.unpack_from("<I", seg.data, i)[0]
        if self.corrupt_addr in self.mem:
            self.mem[self.corrupt_addr] ^= 1
        if self.config_changes_on == os.path.basename(elf):
            self.mem[p2.CONFIG_ADDR] = 0
        return True, "ok"

    def erase(self, peer, address, length):
        self.calls.append(("erase", address))
        self.mem[address] = 0xFFFFFFFF
        return True, "ok"

    def read_memory(self, peer, address, count=1, **kw):
        self.calls.append(("read", address))
        lines = [f"MEMRD 0x{address + 4 * i:08x} 0x{self.mem.get(address + 4 * i, 0xFFFFFFFF):08x}"
                 for i in range(count)]
        return True, "\n".join(lines)


class NoEraseBackend(FakeBackend):
    @property
    def erase(self):
        raise AttributeError("erase")


class TwoSlotTest(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.addCleanup(self.td.cleanup)
        self.boot = os.path.join(self.td.name, "saftyfw_bootloader.elf")
        self.slot = os.path.join(self.td.name, "SaftyFW_slotA.elf")
        self.flat = os.path.join(self.td.name, "SaftyFW.elf")
        make_elf(self.boot, 0x10000000, 0x4000, "abc1234")
        make_elf(self.slot, p2.SLOT_A_BASE, 0x8000, "abc1234")
        make_elf(self.flat, 0x10000000, 0x30000, "abc1234")

    def run_install(self, backend, confirm=True, **kw):
        return p2.install(backend, self.boot, self.slot, confirm=confirm, head_commit="abc1234", **kw)

    def test_dry_run_lists_regions_and_writes_nothing(self):
        be = FakeBackend()
        res = self.run_install(be, confirm=False)
        self.assertTrue(res["ok"])
        self.assertTrue(res["dry_run"])
        self.assertEqual([c for c in be.calls if c[0] != "read"], [])
        names = [r["name"] for r in res["regions"]]
        self.assertEqual(names, ["bootloader", "slotA", "metadata", "metadataBackup", "config"])
        self.assertTrue(all(r["status"] == "dry-run" for r in res["regions"]))

    def test_programs_bootloader_then_slot_a_and_passes(self):
        be = FakeBackend()
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        progs = [c[1] for c in be.calls if c[0] == "program"]
        self.assertEqual(progs, ["saftyfw_bootloader.elf", "SaftyFW_slotA.elf"])
        first_read = next(i for i, c in enumerate(be.calls) if c[0] == "read")
        self.assertLess(first_read, next(i for i, c in enumerate(be.calls) if c[0] == "program"),
                        "config words must be read before any write")
        self.assertTrue(all(r["status"] == "PASS" for r in res["regions"]), res["regions"])

    def test_readback_mismatch_fails_loud_naming_region(self):
        be = FakeBackend(corrupt_addr=p2.SLOT_A_BASE + 8)
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        bad = [r for r in res["regions"] if r["status"] == "FAIL"]
        self.assertEqual([r["name"] for r in bad], ["slotA"])
        self.assertIn("0x10011008", bad[0]["detail"])
        self.assertIn("slotA", res["error"])

    def test_config_change_fails(self):
        res = self.run_install(FakeBackend(config_changes_on="SaftyFW_slotA.elf"))
        self.assertFalse(res["ok"])
        self.assertEqual([r["name"] for r in res["regions"] if r["status"] == "FAIL"], ["config"])

    def programmed(self, be):
        return [c for c in be.calls if c[0] in ("program", "erase")]

    def test_flat_board_metadata_is_classified_before_write_then_erased(self):
        be = FakeBackend(metadata=0x12345678, backup=0xDEADBEEF)
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        kinds = [c[0] for c in be.calls if c[0] in ("program", "erase")]
        self.assertEqual(kinds, ["program", "program", "erase", "erase"])
        self.assertEqual(be.mem[p2.METADATA_ADDR], 0xFFFFFFFF)
        self.assertEqual(be.mem[p2.METADATA_BACKUP_ADDR], 0xFFFFFFFF)
        first_write = next(i for i, c in enumerate(be.calls) if c[0] in ("program", "erase"))
        meta_read = next(i for i, c in enumerate(be.calls) if c == ("read", p2.METADATA_ADDR))
        self.assertLess(meta_read, first_write, "metadata must be read before any write")
        meta = next(r for r in res["regions"] if r["name"] == "metadata")
        self.assertIn("erased", meta["detail"])

    def test_flat_board_dry_run_reports_erase_and_writes_nothing(self):
        be = FakeBackend(metadata=0x12345678)
        res = self.run_install(be, confirm=False)
        self.assertTrue(res["ok"])
        self.assertEqual(self.programmed(be), [])
        self.assertIn("ERASED", next(r for r in res["regions"] if r["name"] == "metadata")["detail"])

    def test_kln1_metadata_is_left_alone(self):
        be = FakeBackend(metadata=p2.METADATA_MAGIC, backup=p2.METADATA_MAGIC)
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        self.assertFalse([c for c in be.calls if c[0] == "erase"])

    def test_flat_board_without_erase_backend_refuses_before_any_write(self):
        be = FakeBackend(metadata=0x12345678, can_erase=False)
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertIn("nothing written", res["error"])
        self.assertEqual(self.programmed(be), [])

    def test_unreadable_metadata_refuses_before_any_write(self):
        be = FakeBackend()
        orig = be.read_memory
        be.read_memory = lambda peer, address, count=1, **kw: (
            (False, "boom") if address == p2.METADATA_ADDR else orig(peer, address, count))
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertEqual(self.programmed(be), [])

    def test_config_sector_b_change_fails(self):
        be = FakeBackend()
        orig = be.program

        def prog(peer, elf):
            out = orig(peer, elf)
            if elf.endswith("SaftyFW_slotA.elf"):
                be.mem[p2.CONFIG_B_ADDR + 8] = 0
            return out
        be.program = prog
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        cfg = next(r for r in res["regions"] if r["name"] == "config")
        self.assertEqual(cfg["status"], "FAIL")
        self.assertIn("0x101b2008", cfg["detail"])

    def test_backup_metadata_changed_unexpectedly_fails(self):
        be = FakeBackend(backup=p2.METADATA_MAGIC)
        orig = be.program

        def prog(peer, elf):
            out = orig(peer, elf)
            be.mem[p2.METADATA_BACKUP_ADDR] = 0x12345678
            return out
        be.program = prog
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertEqual([r["name"] for r in res["regions"] if r["status"] == "FAIL"], ["metadataBackup"])

    def test_running_profile_gate_refuses_and_programs_nothing(self):
        be = FakeBackend()
        res = self.run_install(be, pre_write_check=lambda: "error: a profile is running")
        self.assertFalse(res["ok"])
        self.assertIn("profile is running", res["error"])
        self.assertEqual(self.programmed(be), [])

    def test_small_non_bootloader_image_at_flash_base_refused(self):
        tiny = os.path.join(self.td.name, "tiny_app.elf")
        make_elf(tiny, 0x10000000, 0x4000, "abc1234")
        be = FakeBackend()
        res = p2.install(be, tiny, self.slot, confirm=True, head_commit="abc1234")
        self.assertFalse(res["ok"])
        self.assertIn("not a bootloader image", res["error"])
        self.assertEqual(be.calls, [])
        self.assertEqual(p2.classify_elf(tiny), p2.KIND_FLAT)
        self.assertIsNotNone(p2.flat_refusal(tiny))
        self.assertIsNone(p2.flat_refusal(self.boot))

    def test_commit_mismatch_between_elfs_refuses_even_with_allow_stale(self):
        make_elf(self.boot, 0x10000000, 0x4000, "def5678")
        be = FakeBackend()
        res = self.run_install(be, allow_stale=True)
        self.assertFalse(res["ok"])
        self.assertIn("not the same build", res["error"])
        self.assertEqual(be.calls, [])

    def test_stale_head_refuses_unless_allow_stale(self):
        be = FakeBackend()
        res = p2.install(be, self.boot, self.slot, confirm=True, head_commit="zzz9999")
        self.assertFalse(res["ok"])
        self.assertEqual(be.calls, [])
        res2 = p2.install(FakeBackend(), self.boot, self.slot, confirm=True, head_commit="zzz9999",
                          allow_stale=True)
        self.assertTrue(res2["ok"], res2)

    def test_wrong_kind_refused(self):
        res = p2.install(FakeBackend(), self.flat, self.slot, confirm=True, head_commit="abc1234")
        self.assertFalse(res["ok"])
        self.assertIn("not a bootloader image", res["error"])

    def test_bootloader_program_failure_skips_slot_a(self):
        be = FakeBackend(fail_program="saftyfw_bootloader.elf")
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertEqual([c[1] for c in be.calls if c[0] == "program"], ["saftyfw_bootloader.elf"])


class DebugProgramFlatRefusalTest(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.addCleanup(self.td.cleanup)
        self.flat = os.path.join(self.td.name, "SaftyFW.elf")
        self.slot = os.path.join(self.td.name, "SaftyFW_slotA.elf")
        make_elf(self.flat, 0x10000000, 0x30000, "abc1234")
        make_elf(self.slot, p2.SLOT_A_BASE, 0x8000, "abc1234")

    def call(self, **kw):
        idle = um.patch.object(md, "_esp_profile_running_refusal", return_value=None)
        stale = um.patch.object(md.stale_check, "check_saftyfw_stale", return_value=um.MagicMock(stale=False))
        arch = um.patch.object(md, "_archive_flashed_safty_elf", return_value="")
        prog = um.patch.object(debug_probe, "program", return_value=(True, "ok"))
        with idle, stale, arch, prog as pm:
            out = md.debug_program(peer="pico", confirm=True, **kw)
        return out, pm

    def test_default_flat_refused_with_pointer(self):
        out, pm = self.call()
        self.assertIn("pico_install_two_slot", out)
        self.assertTrue(out.startswith("error"))
        pm.assert_not_called()

    def test_explicit_flat_elf_refused(self):
        out, pm = self.call(elf_path=self.flat)
        self.assertIn("flat", out)
        pm.assert_not_called()

    def test_slot_elf_allowed(self):
        out, pm = self.call(elf_path=self.slot)
        self.assertIn("programmed pico OK", out)
        pm.assert_called_once()

    def test_allow_flat_still_works(self):
        out, pm = self.call(allow_flat=True)
        self.assertIn("programmed pico OK", out)
        pm.assert_called_once_with("pico", None)
        out, pm = self.call(elf_path=self.flat, allow_flat=True)
        self.assertIn("programmed pico OK", out)


class InstallToolWarningTest(unittest.TestCase):
    def test_unreadable_executor_warning_surfaces_in_result(self):
        def pre(action, unreadable_warnings=None):
            unreadable_warnings.append("WARNING: executor unreadable")
            return None
        fake = {"ok": True, "dry_run": False, "regions": [], "error": ""}
        with um.patch.object(md, "_esp_profile_running_refusal", side_effect=pre), \
                um.patch.object(md.pico_two_slot, "install",
                                side_effect=lambda *a, **k: (k["pre_write_check"](), dict(fake))[1]), \
                um.patch.object(md.debug_probe, "_safty_fw_root", return_value="."), \
                um.patch.object(md.debug_probe, "_repo_root", return_value="."), \
                um.patch.object(md.pico_image_freshness, "git_saftyfw_scoped_head", return_value=None):
            out = md.pico_install_two_slot(confirm=True)
        self.assertIn("executor unreadable", out)


class FacadeFindTest(unittest.TestCase):
    def test_kiln_find_ranks_the_tool_first(self):
        from kilnctrl import mcp_server
        from mcpkit.registry import facade_find
        out = facade_find(mcp_server.registry, query="install pico bootloader two slot")
        self.assertTrue(out.lstrip().startswith("pico_install_two_slot("), out[:200])


if __name__ == "__main__":
    unittest.main()
