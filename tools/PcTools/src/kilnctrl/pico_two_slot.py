"""Verified two-slot install of SaftyFW on the RP2040 (docs/PICO_AUTO_UPDATE.md
section 11) plus the ELF classifier that keeps flat images off the
Pico (owner 2026-11-27: no flat image that ESP OTA could not later replace).

Pure logic over an injectable backend (``program(peer, elf)`` and
``read_memory(peer, address, count)``, the two debug_probe functions), so the
unit tests run with a fake backend and never touch OpenOCD or a board.

Flash map (firmware/SaftyFW/bootloader/flash_layout.h): bootloader
0x10000000..0x10010000, metadata sector 0x10010000, slot A 0x10011000, slot B
0x100E1000, config 0x101B1000. The flat SaftyFW.elf links from 0x10000000 too
but is far larger than the 64K bootloader region, so it is told apart by its
extent: any flash segment crossing 0x10010000 and not inside a slot is flat.

The tool also writes the KLN1 metadata record (main and backup sector) that makes slot A the
active, VALID slot with slot B EMPTY, so the bootloader boots slot A directly with no ESP seed
step. The encoder mirrors firmware/SaftyFW/bootloader/metadata.c (bootloader_metadata_pack); the
byte layout is pinned by a golden vector shared with test_bootloader_metadata.c.
"""
from __future__ import annotations

import dataclasses
import os
import re
import struct
import zlib
from pathlib import Path
from typing import Callable, Optional

from . import pico_image_freshness as pif

SEQ_MARGIN = 16  # PT-06: headroom for records the new bootloader appends between our read and the halt
SEQ_LIMIT = 0xFFFFFFFF - SEQ_MARGIN  # PT-08: a valid record at or above this cannot be outranked


BOOTLOADER_TARGET = "saftyfw_bootloader"


def _find_ninja() -> Optional[str]:
    import shutil
    return os.environ.get("KILNCTL_NINJA") or shutil.which("ninja")


def _ninja_dry_run(build_dir: str) -> "tuple[int, str]":
    """Runs `ninja -C <build_dir> -n saftyfw_bootloader` (builds nothing). Raises OSError when ninja
    is missing or cannot run."""
    import subprocess
    exe = _find_ninja()
    if not exe:
        raise OSError("ninja not found on PATH (set KILNCTL_NINJA)")
    cp = subprocess.run([exe, "-C", build_dir, "-n", BOOTLOADER_TARGET], capture_output=True,
                        text=True, timeout=120)
    return cp.returncode, (cp.stdout or "") + (cp.stderr or "")


def bootloader_stale_reason(bootloader_elf: str, runner: Optional[Callable] = None) -> Optional[str]:
    """PT-10/11/12: asks the build itself. None = fresh ("no work to do"); otherwise the reason.
    Fails closed: any error, missing build dir or any pending build step is stale."""
    build_dir = os.path.dirname(os.path.abspath(bootloader_elf))
    if not os.path.isfile(os.path.join(build_dir, "build.ninja")) and runner is None:
        return f"no build.ninja in {build_dir}: cannot tell whether the bootloader is current"
    try:
        rc, out = (runner or _ninja_dry_run)(build_dir)
    except Exception as exc:  # fail closed
        return f"cannot ask ninja whether the bootloader is current ({exc})"
    if rc != 0:
        return f"ninja dry run failed (exit {rc}): {(out or '').strip()[-200:]}"
    if "no work to do" in (out or "").lower():
        return None
    first = next((ln.strip() for ln in (out or "").splitlines() if ln.strip()), "")
    return f"bootloader build is out of date (ninja would run: {first[:120]}): rebuild the bootloader"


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
METADATA_MAGIC = 0x4B4C4E31  # "KLN1" as a big-endian constant, stored little-endian (bytes 31 4E 4C 4B)
SRAM_BASE = 0x20000000
SRAM_END = 0x20042000
BOOTLOADER_VECTORS_ADDR = 0x10000100  # boot2 occupies the first 256 B (bootloader/CMakeLists.txt:16)

# KLN1 record layout, firmware/SaftyFW/bootloader/metadata.c:7-24 and :46-59 (little-endian).
RECORD_LEN = 256
RECORD_CRC_OFF = 252
SLOT_BLOCK_LEN = 117
RECORD_SLOTS_OFF = 16
RECORD_FORMAT_VERSION = 1
SLOT_EMPTY, SLOT_STAGED, SLOT_VALID, SLOT_PENDING_VERIFY, SLOT_BAD = 0, 1, 2, 3, 4
SLOT_STATE_NAMES = {0: "EMPTY", 1: "STAGED", 2: "VALID", 3: "PENDING_VERIFY", 4: "BAD"}
SLOT_A, SLOT_B = 0, 1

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


def vector_table_ok(segs: "list[Segment]", addr: int = BOOTLOADER_VECTORS_ADDR) -> bool:
    """A Cortex-M0+ vector table at ``addr``: initial SP inside RP2040 SRAM and an odd (Thumb)
    reset vector inside the bootloader region 0x10000000..0x10010000."""
    for s in segs:
        if s.paddr <= addr and addr + 8 <= s.paddr + len(s.data):
            sp, reset = struct.unpack_from("<II", s.data, addr - s.paddr)
            return (SRAM_BASE <= sp <= SRAM_END and reset & 1 == 1
                    and XIP_BASE <= reset < BOOTLOADER_END)
    return False


def is_bootloader_identity(elf_path: str, segs: "Optional[list[Segment]]" = None) -> bool:
    """True when the ELF looks like the bootloader: a sane vector table at 0x10000100 AND either the
    marker symbol (bootloader_decide_boot) or "bootloader" in the file name (stripped ELF). The
    symbol alone is weak (it is also linked into the app, SaftyFW/CMakeLists.txt:230), so the
    vector table is always required; the extent check lives in classify_segments."""
    try:
        if segs is None:
            segs = load_flash_segments(elf_path)
    except (OSError, ValueError, struct.error):
        return False
    if not vector_table_ok(segs):
        return False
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
    segs = load_flash_segments(elf_path)
    kind = classify_segments(segs)
    if kind == KIND_BOOTLOADER and not is_bootloader_identity(elf_path, segs):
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


WRITE_FAILED_MARKER = "write_records failed at sector"  # debug_probe.write_records_tcl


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


@dataclasses.dataclass
class SlotMeta:
    state: int = SLOT_EMPTY
    length: int = 0
    crc32: int = 0
    version: bytes = b""
    build_commit: bytes = b""
    build_epoch: int = 0


@dataclasses.dataclass
class MetaRecord:
    seq: int
    active_slot: int
    boot_attempts: int
    slots: "tuple[SlotMeta, SlotMeta]"


def _fixed(b: bytes, n: int) -> bytes:
    return b[:n].ljust(n, b"\0")


def encode_record(rec: MetaRecord) -> bytes:
    """Byte-for-byte bootloader_metadata_pack() (metadata.c:106): 0xFF background, header, two
    117-byte slot blocks (zero-filled, signature and sig_required left zero), CRC-32/IEEE over
    [0, 252) at offset 252."""
    out = bytearray(b"\xff" * RECORD_LEN)
    struct.pack_into("<IHH", out, 0, METADATA_MAGIC, RECORD_FORMAT_VERSION, 0)
    struct.pack_into("<IBBH", out, 8, rec.seq, rec.active_slot, rec.boot_attempts, 0)
    for i, sl in enumerate(rec.slots):
        base = RECORD_SLOTS_OFF + i * SLOT_BLOCK_LEN
        out[base:base + SLOT_BLOCK_LEN] = bytes(SLOT_BLOCK_LEN)
        struct.pack_into("<B3xII", out, base, sl.state, sl.length, sl.crc32)
        out[base + 12:base + 28] = _fixed(sl.version, 16)
        out[base + 28:base + 48] = _fixed(sl.build_commit, 20)
        struct.pack_into("<I", out, base + 48, sl.build_epoch)
    struct.pack_into("<I", out, RECORD_CRC_OFF, zlib.crc32(bytes(out[:RECORD_CRC_OFF])) & 0xFFFFFFFF)
    return bytes(out)


def decode_record(raw: bytes) -> "Optional[MetaRecord]":
    """bootloader_metadata_unpack(): magic, format version and record CRC must all validate."""
    if len(raw) < RECORD_LEN:
        return None
    magic, fmt = struct.unpack_from("<IH", raw, 0)
    if magic != METADATA_MAGIC or fmt != RECORD_FORMAT_VERSION:
        return None
    if struct.unpack_from("<I", raw, RECORD_CRC_OFF)[0] != zlib.crc32(raw[:RECORD_CRC_OFF]) & 0xFFFFFFFF:
        return None
    seq, active, attempts = struct.unpack_from("<IBB", raw, 8)
    slots = []
    for i in range(2):
        base = RECORD_SLOTS_OFF + i * SLOT_BLOCK_LEN
        state, length, crc = struct.unpack_from("<B3xII", raw, base)
        epoch, = struct.unpack_from("<I", raw, base + 48)
        slots.append(SlotMeta(state, length, crc, bytes(raw[base + 12:base + 28]),
                              bytes(raw[base + 28:base + 48]), epoch))
    return MetaRecord(seq, active, attempts, (slots[0], slots[1]))


def find_latest_record(sector: bytes) -> "Optional[MetaRecord]":
    """bootloader_metadata_find_latest(): the valid record with the highest seq in the 16-record log."""
    best = None
    for i in range(METADATA_SECTOR_SIZE // RECORD_LEN):
        rec = decode_record(sector[i * RECORD_LEN:(i + 1) * RECORD_LEN])
        if rec is not None and (best is None or rec.seq > best.seq):
            best = rec
    return best


def flash_image_bytes(segs: "list[Segment]", base: int) -> bytes:
    """The flat byte image the segments occupy from ``base`` to the last byte (gaps 0xFF, as erased flash)."""
    end = max(s.paddr + len(s.data) for s in segs)
    img = bytearray(b"\xff" * (end - base))
    for s in segs:
        img[s.paddr - base:s.paddr - base + len(s.data)] = s.data
    return bytes(img)


def build_slot_a_record(image: bytes, commit: str = "", seq: int = 1) -> bytes:
    """Record that makes slot A the active, VALID slot (state chosen: bootloader_decide_boot,
    metadata.c:324-328, boots a VALID active slot with no boot_attempts counting, so no check-in is
    needed), slot B EMPTY. Length/CRC are of the image written."""
    a = SlotMeta(SLOT_VALID, len(image), zlib.crc32(image) & 0xFFFFFFFF, b"",
                 commit.encode("ascii", "replace"), 0)
    return encode_record(MetaRecord(seq, SLOT_A, 0, (a, SlotMeta())))


META_BLANK, META_KLN1, META_OTHER = "blank", "KLN1", "other"


def classify_metadata_word(word: int) -> str:
    if word == METADATA_BLANK:
        return META_BLANK
    if word == METADATA_MAGIC:
        return META_KLN1
    return META_OTHER


def _read_sector(backend, address: int) -> "tuple[Optional[bytes], str]":
    words, err = _read_words(backend, address, METADATA_SECTOR_SIZE // 4)
    if words is None:
        return None, err
    return struct.pack("<%dI" % len(words), *words), ""


def classify_metadata_sector(sector: bytes) -> str:
    """blank only if every byte is 0xFF; KLN1 only if a record validates; else other. Looking at the
    whole 4 KB sector (not the first word) so a flat image's tail data is not called blank."""
    if sector.count(0xFF) == len(sector):
        return META_BLANK
    return META_KLN1 if find_latest_record(sector) is not None else META_OTHER


def default_elf_paths(safty_fw_root: str) -> "tuple[str, str]":
    root = Path(safty_fw_root)
    return (str(root / "bootloader" / "build" / "saftyfw_bootloader.elf"),
            str(root / "build" / "SaftyFW_slotA.elf"))


def _skip_meta(regions: list, detail: str) -> None:
    for r in regions:
        if r["name"] in ("metadata", "metadataBackup"):
            r["status"], r["detail"] = "SKIPPED", detail


def install(backend, bootloader_elf: str, slot_a_elf: str, confirm: bool, allow_stale: bool = False,
            head_commit: Optional[str] = None,
            pre_write_check: Optional[Callable[[], Optional[str]]] = None,
            bootloader_inputs: Optional[Callable] = None) -> dict:
    # bootloader_inputs: injectable ninja runner (build_dir) -> (rc, output); tests only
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
    if classify_segments(boot_segs) != KIND_BOOTLOADER or not is_bootloader_identity(bootloader_elf, boot_segs):
        return fail(f"{bootloader_elf} is not a bootloader image (classified {classify_segments(boot_segs)}; "
                    f"needs a vector table at 0x{BOOTLOADER_VECTORS_ADDR:08x} (SP in SRAM, Thumb reset in "
                    f"the bootloader region) and symbol {BOOTLOADER_MARKER_SYMBOL} or 'bootloader' in the file name)")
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
    if ident_boot is None:
        # The real saftyfw_bootloader.elf carries no identity, so the commit comparison above cannot
        # run. PT-05: it is a separate CMake project, so an app-only rebuild never relinks it and its
        # mtime says nothing about slot A. It is stale only when one of its INPUTS is newer than it.
        result.setdefault("warnings", []).append(
            "bootloader ELF carries no identity record: same-build check against slot A could not "
            "run (asked ninja whether the bootloader build is current instead)")
        stale = bootloader_stale_reason(bootloader_elf, bootloader_inputs)
        if stale:
            if confirm:
                problems.append(stale)
            else:  # PT-14: a dry run shows it as a warning; only a real write refuses
                result["warnings"].append("bootloader stale: " + stale)
    if problems and not allow_stale:
        return fail("stale/unverifiable image: " + "; ".join(problems) + ". Rebuild, or pass allow_stale=True.")
    if problems:
        result.setdefault("warnings", []).extend(problems)

    plan = []
    for name, segs in (("bootloader", boot_segs), ("slotA", slot_segs)):
        for sg in segs[:MAX_SEGMENTS]:
            plan.append((name, sg))
    state = "planned" if confirm else "dry-run"
    for name, sg in plan:
        regions.append({"name": name, "address": f"0x{sg.paddr:08x}", "bytes": len(sg.data),
                        "status": state, "detail": ""})
    image = flash_image_bytes(slot_segs, SLOT_A_BASE)
    commit = ident_slot.commit if ident_slot is not None else ""
    record = build_slot_a_record(image, commit)
    for nm, addr in (("metadata", METADATA_ADDR), ("metadataBackup", METADATA_BACKUP_ADDR)):
        regions.append({"name": nm, "address": f"0x{addr:08x}", "bytes": RECORD_LEN,
                        "status": state, "detail": ""})
    regions.append({"name": "config", "address": f"0x{CONFIG_ADDR:08x}", "bytes": CONFIG_WORDS * 4,
                    "status": state, "detail": "sectors A and B must be unchanged"})
    result["slot_a_record"] = {"state": "VALID", "length": len(image),
                               "crc32": f"0x{zlib.crc32(image) & 0xFFFFFFFF:08x}", "slot_b": "EMPTY"}

    # Pre-checks: read the WHOLE metadata sectors BEFORE any write (dry run included, so the plan is
    # true). The record is always rewritten (bootloader/main.c:92 enters recovery when no record
    # validates; a surviving old KLN1 record carries the previous slot A CRC/length, which fails the
    # bootloader's per-boot CRC, main.c:249-255). Both sectors are erased whatever they held.
    meta_sec, err1 = _read_sector(backend, METADATA_ADDR)
    back_sec, err2 = _read_sector(backend, METADATA_BACKUP_ADDR)
    if meta_sec is None or back_sec is None:
        return fail("nothing written: metadata classification failed: " + (err1 or err2))
    dropped = []
    # PT-03/PT-06/PT-08: the record seq is computed from a fresh re-read right before the write; here
    # only refuse early when an existing seq cannot be outranked.
    pre = [r.seq for r in (find_latest_record(meta_sec), find_latest_record(back_sec)) if r is not None]
    if pre and max(pre) >= SEQ_LIMIT:
        return fail(f"nothing written: existing metadata seq {max(pre)} is too close to 0xFFFFFFFF to outrank")
    for nm, sec in (("metadata", meta_sec), ("metadataBackup", back_sec)):
        kind = classify_metadata_sector(sec)
        old = find_latest_record(sec)
        r = next(x for x in regions if x["name"] == nm)
        r["detail"] = f"sector holds {kind}; will be erased and rewritten with the slot A record"
        if old is not None and old.slots[SLOT_B].state != SLOT_EMPTY:
            dropped.append(f"{nm}: slot B {SLOT_STATE_NAMES.get(old.slots[SLOT_B].state, '?')} "
                           f"(version {old.slots[SLOT_B].version.rstrip(bytes(1)).decode('ascii', 'replace')!r})")
    if dropped:
        result["slot_b_dropped"] = dropped
        result.setdefault("warnings", []).append(
            "an existing record had a populated slot B; it is dropped (slot B becomes EMPTY): "
            + "; ".join(dropped))
    if not hasattr(backend, "write_records"):
        return fail("nothing written: this backend cannot write the metadata records")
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
                           if name == "slotA" else
                           " -- flat image may be partly erased; Pico may not boot; rerun install"))

    all_ok = True
    for r, (name, sg) in zip(regions, plan):
        want = _expected_words(sg, COMPARE_WORDS)
        got, err = _read_words(backend, sg.paddr, len(want))
        if got is None:
            r["status"], r["detail"] = "FAIL", err
        elif got != want:
            bad = next(i for i, (a, b) in enumerate(zip(got, want)) if a != b)
            r["status"] = "FAIL"
            r["detail"] = (f"mismatch at 0x{sg.paddr + 4 * bad:08x}: read 0x{got[bad]:08x}, "
                           f"ELF has 0x{want[bad]:08x}")
        else:
            r["status"], r["detail"] = "PASS", f"{len(want)} words match"
        all_ok &= r["status"] == "PASS"

    if not all_ok:
        for r in regions:
            if r["name"] in ("metadata", "metadataBackup"):
                r["status"], r["detail"] = "SKIPPED", "image read-back failed; metadata NOT rewritten"
        result["error"] = ("read-back verification FAILED: " + ", ".join(
            r["name"] + "@" + r["address"] for r in regions if r["status"] == "FAIL")
            + " -- bootloader and slot A written, no record; Pico boots recovery (no app); rerun install")
        return result

    # PT-06: program() ends with `verify reset exit`, so the new bootloader may already have booted,
    # failed the old record's slot CRC and appended its own record (seq old_max+1). Re-read both
    # sectors now and add a margin for appends between this read and the halt in write_records.
    meta_sec, err1 = _read_sector(backend, METADATA_ADDR)
    back_sec, err2 = _read_sector(backend, METADATA_BACKUP_ADDR)
    if meta_sec is None or back_sec is None:
        _skip_meta(regions, "metadata re-read failed; metadata NOT rewritten")
        return fail("metadata re-read before write failed (bootloader and slot A are written, no record "
                    "rewritten; Pico boots recovery or the old record; rerun install): " + (err1 or err2))
    seqs = [r.seq for r in (find_latest_record(meta_sec), find_latest_record(back_sec)) if r is not None]
    if seqs and max(seqs) >= SEQ_LIMIT:
        _skip_meta(regions, "seq too close to 0xFFFFFFFF; metadata NOT rewritten")
        return fail(f"metadata seq {max(seqs)} is too close to 0xFFFFFFFF to outrank (bootloader and slot A "
                    "are written, record NOT rewritten)")
    record = build_slot_a_record(image, commit, (max(seqs) + SEQ_MARGIN) if seqs else 1)

    # Backup first, then main: after the first write one valid record always exists, and a torn
    # sequence leaves either only the backup (bootloader reads it, metadata.c:199) or both.
    ok, out = backend.write_records("pico", [(METADATA_BACKUP_ADDR, record), (METADATA_ADDR, record)])
    # debug_probe.write_records reports not-ok for ANY "Error:" line, including the harmless
    # "Failed to select multidrop rp2040.dap1" / "Polling failed" printed by the trailing reset
    # (bench 2026-11-29: false metadata FAIL, sectors read back correct). Only the Tcl catch's own
    # marker proves the erase/write itself failed; otherwise the whole-sector read-back below is the
    # authority and still FAILs on a wrong or missing record.
    if not ok and (WRITE_FAILED_MARKER in (out or "") or not (out or "").strip()):
        for r in regions:
            if r["name"] in ("metadata", "metadataBackup"):
                r["status"], r["detail"] = "FAIL", "erase/write failed"
        return fail(f"metadata erase/write failed (backup sector 0x{METADATA_BACKUP_ADDR:08x} is written "
                    f"first, then main 0x{METADATA_ADDR:08x}; the failing sector is named after "
                    f"'at sector' in the output; bootloader and slot A are written): {(out or '')[-300:]}")
    want_sector = record + b"\xff" * (METADATA_SECTOR_SIZE - len(record))
    for nm, addr in (("metadata", METADATA_ADDR), ("metadataBackup", METADATA_BACKUP_ADDR)):
        r = next(x for x in regions if x["name"] == nm)
        sec, err = _read_sector(backend, addr)
        if sec is None:
            r["status"], r["detail"] = "FAIL", err
        elif sec != want_sector:
            bad = next(i for i in range(METADATA_SECTOR_SIZE) if sec[i] != want_sector[i])
            r["status"] = "FAIL"
            r["detail"] = f"mismatch at 0x{addr + bad:08x}: read 0x{sec[bad]:02x}, wrote 0x{want_sector[bad]:02x}"
        elif decode_record(sec[:RECORD_LEN]) is None:
            r["status"], r["detail"] = "FAIL", "record written but does not validate"
        else:
            r["status"], r["detail"] = "PASS", "record read back (whole 4 KB sector); slot A VALID, slot B EMPTY"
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
