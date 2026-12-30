#!/usr/bin/env python3
"""pico_install_two_slot / debug_program flat-image refusal, against a fake
OpenOCD backend and synthetic ELFs. No board, no OpenOCD.

Run: tools\\PcTools\\.venv\\Scripts\\python.exe -m pytest tools/PcTools/tests/test_pico_two_slot.py -q
"""
from __future__ import annotations

import os
import re
import struct
import sys
import tempfile
import unittest
import unittest.mock as um
import zlib

sys.path.insert(0, os.path.join(os.path.dirname(__file__), "..", "src"))

from kilnctrl import debug_probe, mcp_server_debug as md, pico_image_freshness as pif, pico_two_slot as p2  # noqa: E402


def identity(commit: str, dirty: bool = False) -> bytes:
    c = commit.encode("ascii")
    return struct.pack(pif._STRUCT_FMT, pif.MAGIC0, pif.MAGIC1, pif.RECORD_VERSION, int(dirty), len(c),
                       c.ljust(pif.COMMIT_MAX, b"\0"), 1, 1, pif.MAGIC_END)


def make_elf(path: str, paddr: int, size: int, commit: "str | None" = None, dirty: bool = False,
             vectors: "bool | None" = None, symbols: "tuple[str, ...]" = (),
             sp: int = 0x20041F00, reset: int = 0x10000201) -> bytes:
    """Synthetic 32-bit ELF with one flash PT_LOAD. A bootloader-based image (paddr 0x10000000) gets
    a Cortex-M0+ vector table at 0x10000100 (``vectors`` forces it on/off). ``symbols`` adds a real
    .symtab/.strtab (section headers) so the marker-symbol path is exercised."""
    payload = bytearray((bytes(range(1, 256)) * (size // 255 + 1))[:size])
    if commit is not None:
        payload[64:64 + pif.RECORD_SIZE] = identity(commit, dirty)
    if vectors is None:
        vectors = paddr == 0x10000000
    if vectors and size >= 0x108:
        struct.pack_into("<II", payload, 0x100, sp, reset)
    ehdr = bytearray(52)
    ehdr[:4] = b"\x7fELF"
    ehdr[4], ehdr[5] = 1, 1
    struct.pack_into("<I", ehdr, 0x1C, 52)
    struct.pack_into("<HH", ehdr, 0x2A, 32, 1)
    ph = struct.pack("<8I", 1, 84, paddr, paddr, size, size, 5, 4)
    body = bytes(ehdr) + ph.ljust(32) + bytes(payload)
    if symbols:
        strtab = b"\0" + b"".join(n.encode() + b"\0" for n in symbols)
        symtab = bytes(16)
        off = 1
        for n in symbols:
            symtab += struct.pack("<IIIBBH", off, 0, 0, 0x12, 0, 1)
            off += len(n) + 1
        str_off = len(body)
        sym_off = str_off + len(strtab)
        sh_off = sym_off + len(symtab)
        sh = bytes(40)
        sh += struct.pack("<10I", 0, 2, 0, 0, sym_off, len(symtab), 2, 1, 4, 16)  # .symtab -> link 2
        sh += struct.pack("<10I", 0, 3, 0, 0, str_off, len(strtab), 0, 0, 1, 0)    # .strtab
        body = bytearray(body + strtab + symtab + sh)
        struct.pack_into("<I", body, 0x20, sh_off)
        struct.pack_into("<HH", body, 0x2E, 40, 3)
        body = bytes(body)
    with open(path, "wb") as fh:
        fh.write(body)
    return bytes(payload)


SECTOR = p2.METADATA_SECTOR_SIZE


def sector_of(record: bytes) -> bytes:
    return record + b"\xff" * (SECTOR - len(record))


class FakeBackend:
    """Fake flash: program() copies the ELF's segment into a word dict; write_records() models the
    real thing (whole 4 KB sector erase, then write); read_memory() serves it. Unwritten words read
    as erased (0xFFFFFFFF)."""

    def __init__(self, corrupt_addr=None, metadata=0xFFFFFFFF, config_changes_on=None, fail_program=None,
                 backup=0xFFFFFFFF, can_write=True, meta_sector=None, backup_sector=None,
                 fail_write=False, corrupt_write_addr=None, write_noise=None, noise_skips_write=False):
        self.mem = {p2.CONFIG_ADDR + 4 * i: 0xC0DE0000 + i for i in range(p2.CONFIG_WORDS)}
        self.mem.update({p2.CONFIG_B_ADDR + 4 * i: 0xB0DE0000 + i for i in range(p2.CONFIG_WORDS)})
        self.mem[p2.METADATA_ADDR] = metadata
        self.mem[p2.METADATA_BACKUP_ADDR] = backup
        for addr, sec in ((p2.METADATA_ADDR, meta_sector), (p2.METADATA_BACKUP_ADDR, backup_sector)):
            if sec is not None:
                self._put(addr, sec)
        if not can_write:
            self.__class__ = NoWriteBackend
        self.calls = []
        self.corrupt_addr = corrupt_addr
        self.config_changes_on = config_changes_on
        self.fail_program = fail_program
        self.fail_write = fail_write
        self.corrupt_write_addr = corrupt_write_addr
        self.write_noise = write_noise
        self.noise_skips_write = noise_skips_write

    def _put(self, address, data):
        data = data + b"\xff" * (-len(data) % 4)
        for i in range(0, len(data), 4):
            self.mem[address + i] = struct.unpack_from("<I", data, i)[0]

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

    def write_records(self, peer, writes, sector_size=SECTOR):
        self.calls.append(("write_records", [a for a, _ in writes]))
        if self.fail_write:
            return False, "write_records failed at sector 0x10010000: boom"
        if self.write_noise and self.noise_skips_write:
            return False, self.write_noise
        for address, data in writes:
            for i in range(sector_size // 4):
                self.mem[address + 4 * i] = 0xFFFFFFFF
            self._put(address, data)
            if self.corrupt_write_addr == address:
                self.mem[address + 8] ^= 0x100
        if self.write_noise:
            return False, self.write_noise
        return True, "ok"

    def read_memory(self, peer, address, count=1, **kw):
        self.calls.append(("read", address))
        lines = [f"MEMRD 0x{address + 4 * i:08x} 0x{self.mem.get(address + 4 * i, 0xFFFFFFFF):08x}"
                 for i in range(count)]
        return True, "\n".join(lines)

    def sector(self, address):
        return b"".join(struct.pack("<I", self.mem.get(address + 4 * i, 0xFFFFFFFF)) for i in range(SECTOR // 4))


class NoWriteBackend(FakeBackend):
    @property
    def write_records(self):
        raise AttributeError("write_records")


class TwoSlotTest(unittest.TestCase):
    def setUp(self):
        self.td = tempfile.TemporaryDirectory()
        self.addCleanup(self.td.cleanup)
        self.boot = os.path.join(self.td.name, "saftyfw_bootloader.elf")
        self.slot = os.path.join(self.td.name, "SaftyFW_slotA.elf")
        self.flat = os.path.join(self.td.name, "SaftyFW.elf")
        make_elf(self.boot, 0x10000000, 0x4000, "abc1234")
        self.slot_payload = make_elf(self.slot, p2.SLOT_A_BASE, 0x8000, "abc1234")
        make_elf(self.flat, 0x10000000, 0x30000, "abc1234")

    def run_install(self, backend, confirm=True, **kw):
        return p2.install(backend, self.boot, self.slot, confirm=confirm, head_commit="abc1234", **kw)

    def programmed(self, be):
        return [c for c in be.calls if c[0] in ("program", "write_records")]

    def expected_record(self):
        return p2.build_slot_a_record(self.slot_payload, "abc1234")

    def test_dry_run_lists_regions_and_writes_nothing(self):
        be = FakeBackend(metadata=0x12345678)
        res = self.run_install(be, confirm=False)
        self.assertTrue(res["ok"])
        self.assertTrue(res["dry_run"])
        self.assertEqual(self.programmed(be), [])
        names = [r["name"] for r in res["regions"]]
        self.assertEqual(names, ["bootloader", "slotA", "metadata", "metadataBackup", "config"])
        self.assertTrue(all(r["status"] == "dry-run" for r in res["regions"]))
        self.assertEqual(res["slot_a_record"]["state"], "VALID")
        self.assertEqual(res["slot_a_record"]["length"], len(self.slot_payload))

    def test_programs_bootloader_then_slot_a_then_writes_record_and_passes(self):
        be = FakeBackend()
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        # Record write comes after BOTH programs, backup sector first, then main.
        self.assertEqual(self.programmed(be),
                         [("program", "saftyfw_bootloader.elf"), ("program", "SaftyFW_slotA.elf"),
                          ("write_records", [p2.METADATA_BACKUP_ADDR, p2.METADATA_ADDR])])
        first_read = next(i for i, c in enumerate(be.calls) if c[0] == "read")
        self.assertLess(first_read, next(i for i, c in enumerate(be.calls) if c[0] == "program"),
                        "config words and metadata must be read before any write")
        self.assertTrue(all(r["status"] == "PASS" for r in res["regions"]), res["regions"])
        want = sector_of(self.expected_record())
        self.assertEqual(be.sector(p2.METADATA_ADDR), want)
        self.assertEqual(be.sector(p2.METADATA_BACKUP_ADDR), want)
        rec = p2.find_latest_record(be.sector(p2.METADATA_ADDR))
        self.assertEqual(rec.active_slot, p2.SLOT_A)
        self.assertEqual(rec.boot_attempts, 0)
        self.assertEqual(rec.slots[p2.SLOT_A].state, p2.SLOT_VALID)
        self.assertEqual(rec.slots[p2.SLOT_A].length, len(self.slot_payload))
        self.assertEqual(rec.slots[p2.SLOT_A].crc32, zlib.crc32(self.slot_payload) & 0xFFFFFFFF)
        self.assertEqual(rec.slots[p2.SLOT_B].state, p2.SLOT_EMPTY)

    def test_record_read_back_happens_after_the_write(self):
        be = FakeBackend()
        self.run_install(be)
        w = next(i for i, c in enumerate(be.calls) if c[0] == "write_records")
        after = [c[1] for c in be.calls[w + 1:] if c[0] == "read"]
        self.assertIn(p2.METADATA_ADDR, after)
        self.assertIn(p2.METADATA_BACKUP_ADDR, after)

    def test_readback_mismatch_fails_loud_and_writes_no_record(self):
        be = FakeBackend(corrupt_addr=p2.SLOT_A_BASE + 8)
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        bad = [r for r in res["regions"] if r["status"] == "FAIL"]
        self.assertEqual([r["name"] for r in bad], ["slotA"])
        self.assertIn("0x10011008", bad[0]["detail"])
        self.assertIn("slotA", res["error"])
        self.assertFalse([c for c in be.calls if c[0] == "write_records"])
        self.assertEqual([r["status"] for r in res["regions"] if r["name"].startswith("metadata")],
                         ["SKIPPED", "SKIPPED"])

    def test_config_change_fails(self):
        res = self.run_install(FakeBackend(config_changes_on="SaftyFW_slotA.elf"))
        self.assertFalse(res["ok"])
        self.assertEqual([r["name"] for r in res["regions"] if r["status"] == "FAIL"], ["config"])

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

    def test_flat_board_metadata_is_classified_before_write_then_replaced(self):
        be = FakeBackend(metadata=0x12345678, backup=0xDEADBEEF)
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        want = sector_of(self.expected_record())
        self.assertEqual(be.sector(p2.METADATA_ADDR), want)
        self.assertEqual(be.sector(p2.METADATA_BACKUP_ADDR), want)
        first_write = next(i for i, c in enumerate(be.calls) if c[0] in ("program", "write_records"))
        meta_read = next(i for i, c in enumerate(be.calls) if c == ("read", p2.METADATA_ADDR))
        self.assertLess(meta_read, first_write, "metadata must be read before any write")
        dry = self.run_install(FakeBackend(metadata=0x12345678), confirm=False)
        meta = next(r for r in dry["regions"] if r["name"] == "metadata")
        self.assertIn("holds other", meta["detail"])

    def test_old_kln1_record_with_stale_slot_a_crc_is_replaced_with_fresh_record(self):
        old = p2.encode_record(p2.MetaRecord(7, p2.SLOT_A, 0, (
            p2.SlotMeta(p2.SLOT_VALID, 0x1234, 0xAAAAAAAA, b"", b"old1111", 0), p2.SlotMeta())))
        be = FakeBackend(meta_sector=sector_of(old), backup_sector=sector_of(old))
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        self.assertTrue([c for c in be.calls if c[0] == "write_records"], "a KLN1 board must be rewritten too")
        rec = p2.find_latest_record(be.sector(p2.METADATA_ADDR))
        self.assertEqual(rec.slots[p2.SLOT_A].crc32, zlib.crc32(self.slot_payload) & 0xFFFFFFFF)
        self.assertEqual(rec.slots[p2.SLOT_A].length, len(self.slot_payload))
        self.assertNotIn("slot_b_dropped", res)

    def test_populated_slot_b_is_dropped_and_reported(self):
        old = p2.encode_record(p2.MetaRecord(9, p2.SLOT_B, 0, (
            p2.SlotMeta(p2.SLOT_VALID, 10, 1, b"", b"a", 0),
            p2.SlotMeta(p2.SLOT_VALID, 20, 2, b"1.2.3-b", b"b", 0))))
        be = FakeBackend(meta_sector=sector_of(old))
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        self.assertTrue(res["slot_b_dropped"])
        self.assertIn("1.2.3-b", res["slot_b_dropped"][0])
        self.assertEqual(p2.find_latest_record(be.sector(p2.METADATA_ADDR)).slots[p2.SLOT_B].state, p2.SLOT_EMPTY)

    def test_dry_run_reports_slot_b_drop_and_writes_nothing(self):
        old = p2.encode_record(p2.MetaRecord(9, p2.SLOT_B, 0, (
            p2.SlotMeta(), p2.SlotMeta(p2.SLOT_VALID, 20, 2, b"9.9", b"b", 0))))
        be = FakeBackend(meta_sector=sector_of(old))
        res = self.run_install(be, confirm=False)
        self.assertTrue(res["ok"])
        self.assertTrue(res["slot_b_dropped"])
        self.assertEqual(self.programmed(be), [])

    def test_metadata_write_failure_after_programming_is_reported(self):
        be = FakeBackend(fail_write=True)
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertIn("metadata erase/write failed", res["error"])
        self.assertEqual([r["status"] for r in res["regions"] if r["name"].startswith("metadata")],
                         ["FAIL", "FAIL"])

    NOISE = "Error: Failed to select multidrop rp2040.dap1\nPolling failed"

    def test_reset_noise_after_good_write_still_passes(self):
        res = self.run_install(FakeBackend(write_noise=self.NOISE))
        self.assertTrue(res["ok"], res)
        self.assertEqual([r["status"] for r in res["regions"] if r["name"].startswith("metadata")],
                         ["PASS", "PASS"])

    def test_reset_noise_with_nothing_written_fails_on_readback(self):
        res = self.run_install(FakeBackend(write_noise=self.NOISE, noise_skips_write=True))
        self.assertFalse(res["ok"])
        self.assertEqual([r["status"] for r in res["regions"] if r["name"].startswith("metadata")],
                         ["FAIL", "FAIL"])

    def test_reset_noise_with_corrupt_record_fails(self):
        res = self.run_install(FakeBackend(write_noise=self.NOISE, corrupt_write_addr=p2.METADATA_ADDR))
        self.assertFalse(res["ok"])
        self.assertIn("mismatch at", next(r for r in res["regions"] if r["name"] == "metadata")["detail"])

    def test_metadata_readback_mismatch_fails_naming_region(self):
        be = FakeBackend(corrupt_write_addr=p2.METADATA_ADDR)
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        bad = [r for r in res["regions"] if r["status"] == "FAIL"]
        self.assertEqual([r["name"] for r in bad], ["metadata"])
        self.assertIn("mismatch at 0x10010009", bad[0]["detail"])

    def test_slot_a_program_failure_after_bootloader_says_no_application(self):
        be = FakeBackend(fail_program="SaftyFW_slotA.elf")
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertIn("has no application", res["error"])
        self.assertEqual([c[1] for c in be.calls if c[0] == "program"],
                         ["saftyfw_bootloader.elf", "SaftyFW_slotA.elf"])
        self.assertFalse([c for c in be.calls if c[0] == "write_records"])

    def test_bootloader_program_failure_skips_slot_a(self):
        be = FakeBackend(fail_program="saftyfw_bootloader.elf")
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertEqual([c[1] for c in be.calls if c[0] == "program"], ["saftyfw_bootloader.elf"])

    def test_backend_without_write_records_refuses_before_any_write(self):
        be = FakeBackend(metadata=0x12345678, can_write=False)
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

    def test_real_symtab_marker_accepts_a_name_without_bootloader(self):
        path = os.path.join(self.td.name, "stage_one.elf")
        make_elf(path, 0x10000000, 0x4000, "abc1234", symbols=("main", p2.BOOTLOADER_MARKER_SYMBOL))
        self.assertIn(p2.BOOTLOADER_MARKER_SYMBOL, p2.elf_symbol_names(path))
        self.assertTrue(p2.is_bootloader_identity(path))
        self.assertEqual(p2.classify_elf(path), p2.KIND_BOOTLOADER)
        res = p2.install(FakeBackend(), path, self.slot, confirm=True, head_commit="abc1234")
        self.assertTrue(res["ok"], res)

    def test_symtab_without_the_marker_and_no_name_is_refused(self):
        path = os.path.join(self.td.name, "stage_one.elf")
        make_elf(path, 0x10000000, 0x4000, "abc1234", symbols=("main", "other_symbol"))
        self.assertFalse(p2.is_bootloader_identity(path))
        self.assertEqual(p2.classify_elf(path), p2.KIND_FLAT)

    def test_bad_vector_table_is_refused_even_with_name_and_symbol(self):
        cases = {"no_vectors": dict(vectors=False),
                 "sp_outside_sram": dict(sp=0x30000000),
                 "reset_even": dict(reset=0x10000200),
                 "reset_outside_bootloader": dict(reset=0x10020001),
                 "reset_in_sram": dict(reset=0x20000001)}
        for label, kw in cases.items():
            with self.subTest(label):
                path = os.path.join(self.td.name, f"saftyfw_bootloader_{label}.elf")
                make_elf(path, 0x10000000, 0x4000, "abc1234", symbols=(p2.BOOTLOADER_MARKER_SYMBOL,), **kw)
                self.assertFalse(p2.is_bootloader_identity(path))
                self.assertEqual(p2.classify_elf(path), p2.KIND_FLAT)

    def test_vector_table_ok_boundaries(self):
        def segs(sp, reset):
            data = bytearray(0x200)
            struct.pack_into("<II", data, 0x100, sp, reset)
            return [p2.Segment(0x10000000, bytes(data))]
        self.assertTrue(p2.vector_table_ok(segs(0x20042000, 0x1000FFFF)))
        self.assertFalse(p2.vector_table_ok(segs(0x20042001, 0x10000201)))
        self.assertFalse(p2.vector_table_ok(segs(0x1FFFFFFF, 0x10000201)))
        self.assertFalse(p2.vector_table_ok(segs(0x20041F00, 0x10010001)))
        self.assertFalse(p2.vector_table_ok(segs(0x20041F00, 0x10000200)))
        self.assertFalse(p2.vector_table_ok([p2.Segment(0x10000000, bytes(0x100))]))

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


class PicoInstallPtTest(TwoSlotTest):
    """PT-01..PT-03 (review findings)."""

    def _no_ident_boot(self):
        make_elf(self.boot, 0x10000000, 0x4000, None)
        t = os.path.getmtime(self.boot)
        self.inp = os.path.join(self.td.name, "metadata.c")
        open(self.inp, "w").write("x")
        os.utime(self.inp, (t - 100, t - 100))
        os.utime(self.slot, (t + 5000, t + 5000))  # slot A rebuilt much later: must not matter

    FRESH = staticmethod(lambda d: (0, "ninja: no work to do."))
    DIRTY = staticmethod(lambda d: (0, "[1/2] Building C object foo.c.obj; [2/2] Linking"))

    def test_pt05_fresh_bootloader_passes(self):
        self._no_ident_boot()
        res = self.run_install(FakeBackend(), bootloader_inputs=self.FRESH)
        self.assertTrue(res["ok"], res)
        self.assertTrue(any("no identity" in w for w in res["warnings"]))

    def test_pt10_pending_build_step_refuses_real_write_only(self):
        self._no_ident_boot()
        be = FakeBackend()
        res = self.run_install(be, bootloader_inputs=self.DIRTY)
        self.assertFalse(res["ok"])
        self.assertIn("out of date", res["error"])
        self.assertEqual(self.programmed(be), [])

    def test_pt14_dry_run_passes_with_stale_warning(self):
        self._no_ident_boot()
        res = self.run_install(FakeBackend(), confirm=False, bootloader_inputs=self.DIRTY)
        self.assertTrue(res["ok"], res)
        self.assertTrue(any("bootloader stale" in w for w in res["warnings"]), res["warnings"])

    def test_pt14_allow_stale_downgrades_real_write_refusal(self):
        self._no_ident_boot()
        res = self.run_install(FakeBackend(), bootloader_inputs=self.DIRTY, allow_stale=True)
        self.assertTrue(res["ok"], res)
        self.assertTrue(any("no identity" in w for w in res["warnings"]), res["warnings"])
        self.assertTrue(any("out of date" in w for w in res["warnings"]), res["warnings"])

    def test_pt12_ninja_errors_fail_closed(self):
        self._no_ident_boot()

        def boom(d):
            raise OSError("ninja not found")
        for runner in (boom, lambda d: (1, "ninja: error: loading 'build.ninja'")):
            res = self.run_install(FakeBackend(), bootloader_inputs=runner)
            self.assertFalse(res["ok"], res)
            self.assertIn("stale/unverifiable", res["error"])

    def test_pt12_missing_build_dir_fails_closed(self):
        self._no_ident_boot()  # real runner path: no build.ninja beside the temp ELF
        res = self.run_install(FakeBackend())
        self.assertFalse(res["ok"])
        self.assertIn("no build.ninja", res["error"])

    def test_pt12_nonzero_exit_is_stale_even_with_no_work_text(self):
        r = p2.bootloader_stale_reason(self.boot, lambda d: (1, "ninja: no work to do. (but failed)"))
        self.assertIn("dry run failed", r)

    def test_pt10_reason_helper(self):
        self.assertIsNone(p2.bootloader_stale_reason(self.boot, self.FRESH))
        self.assertIsNotNone(p2.bootloader_stale_reason(self.boot, self.DIRTY))

    def test_pt02_messages_state_board_state(self):
        res = self.run_install(FakeBackend(fail_program="saftyfw_bootloader.elf"))
        self.assertIn("partly erased; Pico may not boot; rerun install", res["error"])
        res = self.run_install(FakeBackend(corrupt_addr=p2.SLOT_A_BASE))
        self.assertIn("no record; Pico boots recovery (no app); rerun install", res["error"])
        res = self.run_install(FakeBackend(fail_write=True))
        self.assertIn("backup sector 0x", res["error"])
        self.assertIn("at sector", res["error"])

    def test_pt02_write_records_tcl_resets_unconditionally(self):
        from kilnctrl import debug_probe as dp
        tcl = dp.write_records_tcl("adapter; ", "set kc_sector 0x1; flash erase_address 0x1 0x1000; ")
        self.assertIn("catch {", tcl)
        self.assertLess(tcl.index("catch {"), tcl.index("reset run"))
        self.assertLess(tcl.index("kc_err]"), tcl.index("reset run"))
        self.assertLess(tcl.index("reset run"), tcl.index("echo \"write_records failed at sector"))
        self.assertNotIn("puts stderr", tcl)
        self.assertTrue(tcl.endswith("exit"))

    def test_pt03_seq_beats_existing_records(self):
        def rec(seq):
            return sector_of(p2.encode_record(p2.MetaRecord(seq, p2.SLOT_A, 0, (p2.SlotMeta(), p2.SlotMeta()))))
        be = FakeBackend(meta_sector=rec(5), backup_sector=rec(3))
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        self.assertEqual(p2.decode_record(be.sector(p2.METADATA_ADDR)[:p2.RECORD_LEN]).seq, 21)
        self.assertEqual(p2.decode_record(be.sector(p2.METADATA_BACKUP_ADDR)[:p2.RECORD_LEN]).seq, 21)

    def test_pt03_fresh_board_seq_one(self):
        be = FakeBackend()
        self.assertTrue(self.run_install(be)["ok"])
        self.assertEqual(p2.decode_record(be.sector(p2.METADATA_ADDR)[:p2.RECORD_LEN]).seq, 1)


class SeqRaceBackend(FakeBackend):
    """The new bootloader boots after program() and appends a record with seq 7."""
    def program(self, peer, elf):
        r = super().program(peer, elf)
        rec = p2.encode_record(p2.MetaRecord(7, p2.SLOT_A, 0, (p2.SlotMeta(), p2.SlotMeta())))
        self._put(p2.METADATA_ADDR, rec + bytes([255]) * (SECTOR - len(rec)))
        return r


class SeqMaxBackend(FakeBackend):
    def program(self, peer, elf):
        r = super().program(peer, elf)
        rec = p2.encode_record(p2.MetaRecord(0xFFFFFFF5, p2.SLOT_A, 0, (p2.SlotMeta(), p2.SlotMeta())))
        self._put(p2.METADATA_ADDR, rec + bytes([255]) * (SECTOR - len(rec)))
        return r


class RereadFailBackend(FakeBackend):
    """read_memory fails for the metadata sector once program() has run."""
    programmed_once = False

    def program(self, peer, elf):
        self.programmed_once = True
        return super().program(peer, elf)

    def read_memory(self, peer, address, count=1, **kw):
        if self.programmed_once and address == p2.METADATA_ADDR and count > 100:
            return False, "read boom"
        return super().read_memory(peer, address, count, **kw)


class PicoInstallSeqTest(TwoSlotTest):
    def _meta_skipped(self, res):
        regs = [r for r in res["regions"] if r["name"] in ("metadata", "metadataBackup")]
        self.assertEqual(len(regs), 2)
        for r in regs:
            self.assertEqual(r["status"], "SKIPPED", r)

    def test_pt13_seq_limit_after_program_marks_skipped(self):
        res = self.run_install(SeqMaxBackend())
        self.assertFalse(res["ok"])
        self.assertIn("too close", res["error"])
        self._meta_skipped(res)

    def test_pt13_reread_failure_marks_skipped(self):
        res = self.run_install(RereadFailBackend())
        self.assertFalse(res["ok"])
        self.assertIn("re-read", res["error"])
        self._meta_skipped(res)

    def test_pt06_seq_from_fresh_read_plus_margin(self):
        be = SeqRaceBackend()
        res = self.run_install(be)
        self.assertTrue(res["ok"], res)
        self.assertEqual(p2.decode_record(be.sector(p2.METADATA_ADDR)[:p2.RECORD_LEN]).seq, 23)

    def test_pt08_seq_near_max_fails_cleanly(self):
        rec = p2.encode_record(p2.MetaRecord(0xFFFFFFF5, p2.SLOT_A, 0, (p2.SlotMeta(), p2.SlotMeta())))
        be = FakeBackend(meta_sector=sector_of(rec))
        res = self.run_install(be)
        self.assertFalse(res["ok"])
        self.assertIn("too close to 0xFFFFFFFF", res["error"])
        self.assertEqual(self.programmed(be), [])


class MetadataSectorTest(unittest.TestCase):
    def test_classify_whole_sector_not_first_word(self):
        rec = p2.build_slot_a_record(b"x" * 64, "abc")
        self.assertEqual(p2.classify_metadata_sector(b"\xff" * SECTOR), p2.META_BLANK)
        tail = bytearray(b"\xff" * SECTOR)
        tail[0x800] = 0x12  # first word still erased, data further in: NOT blank
        self.assertEqual(p2.classify_metadata_sector(bytes(tail)), p2.META_OTHER)
        self.assertEqual(p2.classify_metadata_sector(sector_of(rec)), p2.META_KLN1)
        bad = bytearray(sector_of(rec))
        bad[100] ^= 1  # magic present but CRC broken
        self.assertEqual(p2.classify_metadata_sector(bytes(bad)), p2.META_OTHER)

    def test_latest_record_is_highest_seq_in_the_log(self):
        def r(seq):
            return p2.encode_record(p2.MetaRecord(seq, p2.SLOT_A, 0, (p2.SlotMeta(p2.SLOT_VALID, seq, 1), p2.SlotMeta())))
        log = r(3) + r(9) + r(5) + b"\xff" * (SECTOR - 3 * p2.RECORD_LEN)
        self.assertEqual(p2.find_latest_record(log).seq, 9)

    def test_fake_backend_models_whole_sector_erase(self):
        be = FakeBackend(meta_sector=b"\x00" * SECTOR)
        be.write_records("pico", [(p2.METADATA_ADDR, b"\x01\x02\x03\x04")])
        sec = be.sector(p2.METADATA_ADDR)
        self.assertEqual(sec[:4], b"\x01\x02\x03\x04")
        self.assertEqual(sec[4:], b"\xff" * (SECTOR - 4))


class GoldenVectorTest(unittest.TestCase):
    """The same two byte strings are #defined in test_bootloader_metadata.c, where the C bootloader
    must reproduce them from the struct and accept them. A layout change on either side fails one."""
    C_FILE = os.path.join(os.path.dirname(__file__), "..", "..", "..", "firmware", "SaftyFW", "test",
                          "test_bootloader_metadata.c")

    @classmethod
    def golden(cls, name):
        text = open(cls.C_FILE, encoding="utf-8").read()
        m = re.search(r'#define %s "([0-9a-f]+)"' % name, text)
        assert m, name
        return bytes.fromhex(m.group(1))

    def test_slot_a_only_vector_matches_the_python_encoder(self):
        want = self.golden("GOLDEN_SLOT_A_ONLY_HEX")
        rec = p2.encode_record(p2.MetaRecord(1, p2.SLOT_A, 0, (
            p2.SlotMeta(p2.SLOT_VALID, 0x12345, 0xDEADBEEF, b"", b"abc1234def56", 0), p2.SlotMeta())))
        self.assertEqual(rec, want)
        self.assertEqual(want[:4], bytes([0x31, 0x4E, 0x4C, 0x4B]))

    def test_both_slots_vector_matches_the_python_encoder(self):
        want = self.golden("GOLDEN_BOTH_SLOTS_HEX")
        rec = p2.decode_record(want)
        self.assertIsNotNone(rec)
        self.assertEqual(p2.encode_record(rec), want)
        self.assertEqual((rec.seq, rec.active_slot, rec.boot_attempts), (0x01020304, 1, 2))
        self.assertEqual(rec.slots[0].version, b"1.2.3-a".ljust(16, b"\0"))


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
