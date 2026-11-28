"""Verified two-slot install of SaftyFW on the RP2040 (docs/PICO_AUTO_UPDATE.md
section 11, steps 1-3) plus the ELF classifier that keeps flat images off the
Pico (owner 2026-11-27: no flat image that ESP OTA could not later replace).

Pure logic over an injectable backend (``program(peer, elf)`` and
``read_memory(peer, address, count)``, the two debug_probe functions), so the
unit tests run with a fake backend and never touch OpenOCD or a board.

Flash map (firmware/SaftyFW/bootloader/flash_layout.h): bootloader
0x10000000..0x10010000, metadata sector 0x10010000, slot A 0x10011000, slot B
0x100E1000, config 0x101B1000. The flat SaftyFW.elf links from 0x10000000 too
but is far larger than the 64K bootloader region, so it is told apart by its
extent: any flash segment crossing 0x10010000 and not inside a slot is flat.
"""
from __future__ import annotations

import dataclasses
import re
import struct
from pathlib import Path
from typing import Callable, Optional

from . import pico_image_freshness as pif

XIP_BASE = 0x10000000
BOOTLOADER_END = 0x10010000
METADATA_ADDR = 0x10010000
SLOT_A_BASE = 0x10011000
SLOT_B_BASE = 0x100E1000
SLOT_SIZE = 0x000D0000
CONFIG_ADDR = 0x101B1000
CONFIG_B_ADDR = 0x101B2000
METADATA_BACKUP_ADDR = 0x101C1000
METADATA_SECTOR_SIZE = 0x1000
CONFIG_WORDS = 16
BOOTLOADER_MARKER_SYMBOL = "bootloader_decide_boot"  # firmware/SaftyFW/bootloader/metadata.c:314
COMPARE_WORDS = 16
MAX_SEGMENTS = 4
METADATA_BLANK = 0xFFFFFFFF
METADATA_MAGIC = 0x314E4C4B  # "KLN1" little-endian

KIND_BOOTLOADER = "bootloader"
KIND_SLOT_A = "slotA"
KIND_SLOT_B = "slotB"
KIND_FLAT = "flat"

_MEMRD = re.compile(r"MEMRD 0x([0-9a-fA-F]+) 0x([0-9a-fA-F]+)")


@dataclasses.dataclass(frozen=True)
class Segment:
    paddr: int
    data: bytes


def load_flash_segments(elf_path: str) -> "list[Segment]":
    """Flash (XIP) PT_LOAD segments of a 32-bit little-endian ELF. Raises
    ValueError on anything that is not one or has no flash segment."""
    raw = Path(elf_path).read_bytes()
    if len(raw) < 52 or raw[:4] != b"\x7fELF" or raw[4] != 1 or raw[5] != 1:
        raise ValueError(f"not a 32-bit little-endian ELF: {elf_path}")
    phoff, = struct.unpack_from("<I", raw, 0x1C)
    phentsize, phnum = struct.unpack_from("<HH", raw, 0x2A)
    segs: "list[Segment]" = []
    for i in range(phnum):
        p_type, p_off, _vaddr, p_paddr, p_filesz, _memsz, _fl, _al = struct.unpack_from(
            "<8I", raw, phoff + i * phentsize)
        if p_type != 1 or p_filesz == 0:
            continue
        if not (XIP_BASE <= p_paddr < XIP_BASE + 0x01000000):
            continue
        segs.append(Segment(p_paddr, raw[p_off:p_off + p_filesz]))
    if not segs:
        raise ValueError(f"no flash (0x10xxxxxx) PT_LOAD segment in {elf_path}")
    return sorted(segs, key=lambda s: s.paddr)


def elf_symbol_names(elf_path: str) -> "set[str]":
    """Names in the ELF's .symtab (empty when stripped or no section headers)."""
    raw = Path(elf_path).read_bytes()
    names: "set[str]" = set()
    if len(raw) < 52:
        return names
    shoff, = struct.unpack_from("<I", raw, 0x20)
    shentsize, shnum = struct.unpack_from("<HH", raw, 0x2E)
    if shoff == 0 or shnum == 0 or shentsize < 40 or shoff + shnum * shentsize > len(raw):
        return names
    secs = [struct.unpack_from("<10I", raw, shoff + i * shentsize) for i in range(shnum)]
    for _n, typ, _f, _a, off, size, link, _i, _al, entsize in secs:
        if typ != 2 or entsize < 16 or link >= len(secs):
            continue
        stroff, strsize = secs[link][4], secs[link][5]
        strtab = raw[stroff:stroff + strsize]
        for k in range(size // entsize):
            name_off, = struct.unpack_from("<I", raw, off + k * entsize)
            end = strtab.find(b"\0", name_off)
            if end > name_off:
                names.add(strtab[name_off:end].decode("ascii", "replace"))
    return names


def is_bootloader_identity(elf_path: str) -> bool:
    """True when the ELF carries the bootloader's marker symbol (bootloader_decide_boot, linked
    only into the bootloader); falls back to the file name containing "bootloader" when the ELF
    has no symbol table. The bootloader ELF has no dedicated identity section."""
    try:
        if BOOTLOADER_MARKER_SYMBOL in elf_symbol_names(elf_path):
            return True
    except (OSError, struct.error):
        pass
    return "bootloader" in Path(elf_path).name.lower()


def classify_segments(segs: "list[Segment]") -> str:
    lo = min(s.paddr for s in segs)
    hi = max(s.paddr + len(s.data) for s in segs)
    if SLOT_A_BASE <= lo and hi <= SLOT_A_BASE + SLOT_SIZE:
        return KIND_SLOT_A
    if SLOT_B_BASE <= lo and hi <= SLOT_B_BASE + SLOT_SIZE:
        return KIND_SLOT_B
    if lo >= XIP_BASE and hi <= BOOTLOADER_END:
        return KIND_BOOTLOADER
    return KIND_FLAT


def classify_elf(elf_path: str) -> str:
    kind = classify_segments(load_flash_segments(elf_path))
    if kind == KIND_BOOTLOADER and not is_bootloader_identity(elf_path):
        return KIND_FLAT  # small image at 0x10000000 that is not the bootloader: never allowed
    return kind


def flat_refusal(elf_path: Optional[str]) -> Optional[str]:
    """Refusal text for debug_program(peer="pico") unless the ELF is a
    bootloader or slot image; None when it may proceed."""
    pointer = ("use pico_install_two_slot(confirm=True) -- it writes the bootloader and slot A as "
               "one verified unit so the ESP can OTA the Pico. A flat image needs allow_flat=True, "
               "and only when the owner asked for that flash.")
    if elf_path is None:
        return "error: refusing to flash the flat SaftyFW.elf (the default): ESP OTA cannot replace it. " + pointer
    try:
        kind = classify_elf(elf_path)
    except (OSError, ValueError) as exc:
        return f"error: cannot classify {elf_path} as a bootloader or slot image ({exc}). " + pointer
    if kind == KIND_FLAT:
        return f"error: {elf_path} is a flat (non-slot) image: ESP OTA cannot replace it. " + pointer
    return None


def parse_words(output: str) -> "dict[int, int]":
    return {int(a, 16): int(v, 16) for a, v in _MEMRD.findall(output or "")}


def _read_words(backend, address: int, count: int) -> "tuple[Optional[list[int]], str]":
    ok, out = backend.read_memory("pico", address, count)
    words = parse_words(out)
    got = [words.get(address + 4 * i) for i in range(count)]
    if not ok or any(w is None for w in got):
        return None, f"read of {count} words at 0x{address:08x} failed: {(out or '')[-200:]}"
    return got, ""


def _expected_words(seg: Segment, n: int) -> "list[int]":
    data = seg.data[: n * 4]
    data = data + b"\xff" * (-len(data) % 4)
    return list(struct.unpack("<%dI" % (len(data) // 4), data))


def _identity(segs: "list[Segment]") -> "Optional[pif.ImageIdentity]":
    for s in segs:
        found = pif.find_all_identities(s.data)
        if found:
            return found[0]
    return None


META_BLANK, META_KLN1, META_OTHER = "blank", "KLN1", "other"


def classify_metadata_word(word: int) -> str:
    if word == METADATA_BLANK:
        return META_BLANK
    if word == METADATA_MAGIC:
        return META_KLN1
    return META_OTHER


def default_elf_paths(safty_fw_root: str) -> "tuple[str, str]":
    root = Path(safty_fw_root)
    return (str(root / "bootloader" / "build" / "saftyfw_bootloader.elf"),
            str(root / "build" / "SaftyFW_slotA.elf"))


def install(backend, bootloader_elf: str, slot_a_elf: str, confirm: bool, allow_stale: bool = False,
            head_commit: Optional[str] = None,
            pre_write_check: Optional[Callable[[], Optional[str]]] = None) -> dict:
    """Plan (confirm False) or run (confirm True) the verified install.

    Returns {"ok", "dry_run", "regions": [{name,address,bytes,status,detail}], "error"}.
    Nothing is written unless every pre-check passed."""
    regions: list = []
    result = {"ok": False, "dry_run": not confirm, "regions": regions, "error": ""}

    def fail(msg: str) -> dict:
        result["error"] = msg
        return result

    try:
        boot_segs = load_flash_segments(bootloader_elf)
        slot_segs = load_flash_segments(slot_a_elf)
    except (OSError, ValueError) as exc:
        return fail(f"cannot load ELF (build it first): {exc}")
    if classify_segments(boot_segs) != KIND_BOOTLOADER or not is_bootloader_identity(bootloader_elf):
        return fail(f"{bootloader_elf} is not a bootloader image (classified {classify_segments(boot_segs)}; "
                    f"needs symbol {BOOTLOADER_MARKER_SYMBOL} or 'bootloader' in the file name)")
    if classify_segments(slot_segs) != KIND_SLOT_A:
        return fail(f"{slot_a_elf} is not a slot A image (classified {classify_segments(slot_segs)})")

    # Same-build check: slot A identity against the bootloader's (when it carries a record) and
    # against scoped HEAD.
    ident_slot = _identity(slot_segs)
    ident_boot = _identity(boot_segs)
    problems: list = []
    if ident_slot is None:
        problems.append("slot A ELF has no saftyfw_image_identity_t record")
    else:
        if ident_boot is not None and (ident_boot.commit != ident_slot.commit
                                       or ident_boot.dirty != ident_slot.dirty):
            return fail(f"bootloader commit {ident_boot.commit} (dirty={ident_boot.dirty}) differs from "
                        f"slot A commit {ident_slot.commit} (dirty={ident_slot.dirty}): not the same build. "
                        "Rebuild both; allow_stale does not override this.")
        if ident_slot.dirty:
            problems.append("slot A was built from a dirty tree")
        if head_commit and ident_slot.commit != head_commit:
            problems.append(f"slot A commit {ident_slot.commit} is not scoped HEAD {head_commit}")
    if problems and not allow_stale:
        return fail("stale/unverifiable image: " + "; ".join(problems) + ". Rebuild, or pass allow_stale=True.")
    if problems:
        result["warnings"] = problems

    plan = []
    for name, segs in (("bootloader", boot_segs), ("slotA", slot_segs)):
        for s in segs[:MAX_SEGMENTS]:
            plan.append((name, s))
    state = "planned" if confirm else "dry-run"
    for name, s in plan:
        regions.append({"name": name, "address": f"0x{s.paddr:08x}", "bytes": len(s.data),
                        "status": state, "detail": ""})
    regions.append({"name": "metadata", "address": f"0x{METADATA_ADDR:08x}", "bytes": 4,
                    "status": state, "detail": ""})
    regions.append({"name": "metadataBackup", "address": f"0x{METADATA_BACKUP_ADDR:08x}", "bytes": 4,
                    "status": state, "detail": ""})
    regions.append({"name": "config", "address": f"0x{CONFIG_ADDR:08x}", "bytes": CONFIG_WORDS * 4,
                    "status": state, "detail": "sectors A and B must be unchanged"})

    # Pre-checks: read and classify BEFORE any write (dry run included, so the plan is true).
    # Flat-board policy: bootloader/main.c:92 enters recovery when no metadata record validates,
    # and metadata.c:143 rejects anything without the KLN1 magic. Over a flat board the metadata
    # sector holds flat-image code; left alone the bootloader finds no record and enters recovery
    # with undefined sector contents. So when a sector is neither blank nor KLN1 it is ERASED
    # (metadata and its backup) to the documented fresh state; the ESP relay (ota_update_pico,
    # recovery_update.c) then seeds the first KLN1 record (PICO_AUTO_UPDATE.md section 11 step 2)
    # and slot A boots after that. Seeding a KLN1 record from the PC is NOT done: it needs a
    # flash-write path plus CRC/layout duplication with no bench verification.
    meta_word, err1 = _read_words(backend, METADATA_ADDR, 1)
    back_word, err2 = _read_words(backend, METADATA_BACKUP_ADDR, 1)
    if meta_word is None or back_word is None:
        return fail("nothing written: metadata classification failed: " + (err1 or err2))
    meta_kind = classify_metadata_word(meta_word[0])
    back_kind = classify_metadata_word(back_word[0])
    erase_targets = []
    if meta_kind == META_OTHER:
        erase_targets.append(("metadata", METADATA_ADDR))
    if back_kind == META_OTHER:
        erase_targets.append(("metadataBackup", METADATA_BACKUP_ADDR))
    for r in regions:
        for nm, word, kind in (("metadata", meta_word[0], meta_kind), ("metadataBackup", back_word[0], back_kind)):
            if r["name"] == nm:
                r["detail"] = f"reads 0x{word:08x} ({kind})" + (
                    "; will be ERASED (flat-image data; bootloader enters recovery until the ESP relay "
                    "seeds KLN1)" if kind == META_OTHER else "")
    if erase_targets and not hasattr(backend, "erase"):
        return fail("nothing written: metadata holds non-blank, non-KLN1 data (a flat image?) and this "
                    "backend cannot erase it")
    if not confirm:
        result["ok"] = True
        return result

    if pre_write_check is not None:
        msg = pre_write_check()
        if msg:
            return fail(msg)

    cfg_a_before, err = _read_words(backend, CONFIG_ADDR, CONFIG_WORDS)
    cfg_b_before, err_b = _read_words(backend, CONFIG_B_ADDR, CONFIG_WORDS)
    if cfg_a_before is None or cfg_b_before is None:
        return fail("nothing written: " + (err or err_b))
    cfg_before = cfg_a_before + cfg_b_before

    for name, path in (("bootloader", bootloader_elf), ("slotA", slot_a_elf)):
        ok, out = backend.program("pico", path)
        if not ok:
            for r in regions:
                if r["name"] == name:
                    r["status"], r["detail"] = "FAIL", "program failed"
            return fail(f"program of {name} failed: {(out or '')[-300:]}"
                        + (" -- the bootloader is written but slot A is NOT; the Pico has no application"
                           if name == "slotA" else ""))
    for name, addr in erase_targets:
        ok, out = backend.erase("pico", addr, METADATA_SECTOR_SIZE)
        if not ok:
            for r in regions:
                if r["name"] == name:
                    r["status"], r["detail"] = "FAIL", "erase failed"
            return fail(f"erase of {name} failed: {(out or '')[-300:]}")

    all_ok = True
    for r, (name, s) in zip(regions, plan):
        want = _expected_words(s, COMPARE_WORDS)
        got, err = _read_words(backend, s.paddr, len(want))
        if got is None:
            r["status"], r["detail"] = "FAIL", err
        elif got != want:
            bad = next(i for i, (a, b) in enumerate(zip(got, want)) if a != b)
            r["status"] = "FAIL"
            r["detail"] = (f"mismatch at 0x{s.paddr + 4 * bad:08x}: read 0x{got[bad]:08x}, "
                           f"ELF has 0x{want[bad]:08x}")
        else:
            r["status"], r["detail"] = "PASS", f"{len(want)} words match"
        all_ok &= r["status"] == "PASS"

    for name, addr, kind in (("metadata", METADATA_ADDR, meta_kind),
                             ("metadataBackup", METADATA_BACKUP_ADDR, back_kind)):
        r = next(x for x in regions if x["name"] == name)
        got, err = _read_words(backend, addr, 1)
        want_ok = (META_BLANK, META_KLN1) if kind == META_OTHER else (kind,)
        if got is None:
            r["status"], r["detail"] = "FAIL", err
        elif classify_metadata_word(got[0]) in want_ok:
            r["status"] = "PASS"
            r["detail"] = (f"erased (was {kind}); " if kind == META_OTHER else "") + f"reads 0x{got[0]:08x}"
        else:
            r["status"], r["detail"] = "FAIL", f"reads 0x{got[0]:08x} after install, expected {' or '.join(want_ok)}"
        all_ok &= r["status"] == "PASS"

    cfg = next(r for r in regions if r["name"] == "config")
    after_a, err = _read_words(backend, CONFIG_ADDR, CONFIG_WORDS)
    after_b, err_b = _read_words(backend, CONFIG_B_ADDR, CONFIG_WORDS)
    after = None if after_a is None or after_b is None else after_a + after_b
    if after is None:
        cfg["status"], cfg["detail"] = "FAIL", err or err_b
    elif after != cfg_before:
        bad = next(i for i, (x, y) in enumerate(zip(after, cfg_before)) if x != y)
        addr = CONFIG_ADDR + 4 * bad if bad < CONFIG_WORDS else CONFIG_B_ADDR + 4 * (bad - CONFIG_WORDS)
        cfg["status"] = "FAIL"
        cfg["detail"] = f"config changed at 0x{addr:08x}: {cfg_before[bad]:#010x} -> {after[bad]:#010x}"
    else:
        cfg["status"], cfg["detail"] = "PASS", "unchanged (sectors A and B)"
    all_ok &= cfg["status"] == "PASS"

    result["ok"] = all_ok
    if not all_ok:
        result["error"] = "read-back verification FAILED: " + ", ".join(
            r["name"] + "@" + r["address"] for r in regions if r["status"] == "FAIL")
    return result
