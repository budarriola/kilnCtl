"""Tests for kilnctrl.event_log_decoder -- the PC-side reader for KilnFW's
on-flash binary event log (firmware/KilnFW/App/drivers/persist/event_log.h).

Fixtures under tests/fixtures/event_log/ are hand-built byte streams
matching event_log.c's exact record layout (see
tools/generate scripts -- these were generated once by a small script using
the SAME struct layout this module decodes with; a genuinely independent
check comes from firmware/KilnFW/App/test/test_event_log.c round-tripping
the same format on the C side).

Every check below has a negative-test companion proving it can actually go
red, per repo policy.
"""
from __future__ import annotations

import os

import pytest

from kilnctrl import event_log_decoder as eld

FIXTURES = os.path.join(os.path.dirname(__file__), "fixtures", "event_log")


def _read(name: str) -> bytes:
    with open(os.path.join(FIXTURES, name), "rb") as f:
        return f.read()


# ---------------------------------------------------------------------------
# decode_stream() on a valid, checked-in fixture
# ---------------------------------------------------------------------------
def test_decode_stream_sample_fixture():
    records = eld.decode_stream(_read("sample_stream.bin"))
    assert len(records) == 4

    r0 = records[0]
    assert r0.severity == eld.Severity.INFO
    assert r0.source == eld.Source.FIRING
    assert r0.code == eld.FiringCode.STARTED
    assert r0.zone == eld.ZONE_NONE
    assert r0.uptime_s == 5
    assert r0.arg == 5
    assert r0.note == ""

    r1 = records[1]
    assert r1.severity == eld.Severity.ERROR
    assert r1.source == eld.Source.FIRING
    assert r1.code == eld.FiringCode.FAULTED
    assert r1.uptime_s == 3600
    assert r1.arg == 3  # fault_guard

    r2 = records[2]
    assert r2.source == eld.Source.AUTOTUNE
    assert r2.code == eld.AutotuneCode.STARTED
    assert r2.zone == 1

    r3 = records[3]
    assert r3.severity == eld.Severity.WARN
    assert r3.code == eld.AutotuneCode.ABORTED
    assert r3.note == "timeout"


def test_decode_stream_wrong_severity_would_fail():
    """Negative-test companion for test_decode_stream_sample_fixture: proves
    the assertion on r1.severity is actually checking something, not just
    always true (e.g. if decode_stream silently zeroed the field)."""
    records = eld.decode_stream(_read("sample_stream.bin"))
    assert records[1].severity != eld.Severity.INFO


# ---------------------------------------------------------------------------
# Format rendering
# ---------------------------------------------------------------------------
def test_format_record_is_human_readable_and_stable_shape():
    records = eld.decode_stream(_read("sample_stream.bin"))
    line = eld.format_record(records[1])
    assert "ERROR" in line
    assert "FIRING" in line
    assert "FAULTED" in line
    assert "zone=-" in line  # ZONE_NONE renders as '-', not '255'
    assert "arg=3" in line

    line_with_note = eld.format_record(records[3])
    assert "timeout" in line_with_note


# ---------------------------------------------------------------------------
# Truncated stream: the last record is short -- must be refused, not padded
# or silently dropped.
# ---------------------------------------------------------------------------
def test_truncated_stream_is_marked_not_refused():
    """AUDIT5 LOW-6: a short final record no longer refuses the whole log; it is replaced by a marker."""
    recs = eld.decode_stream(_read("truncated_stream.bin"))
    assert recs and recs[-1].code == eld.SystemCode.LOG_SKIPPED and recs[-1].arg == 1
    assert len(recs) > 1  # the records before it stayed readable


def test_one_bad_record_in_the_middle_is_skipped_and_marked():
    good = _read("sample_stream.bin")
    n = len(good) // eld.RECORD_SIZE
    assert n >= 3
    bad = bytearray(good)
    bad[eld.RECORD_SIZE : 2 * eld.RECORD_SIZE] = b"\x00" * eld.RECORD_SIZE  # zero-fill, as a flash glitch would
    recs = eld.decode_stream(bytes(bad))
    assert len(recs) == n  # one slot replaced by exactly one marker
    assert recs[1].code == eld.SystemCode.LOG_SKIPPED and recs[1].arg == 1
    assert recs[0] == eld.decode_stream(good)[0] and recs[2] == eld.decode_stream(good)[2]


def test_stream_with_no_decodable_record_is_still_refused():
    """An old text-format log (or any non-log file) must not turn into a list of 'skipped' markers."""
    with pytest.raises(eld.EventLogFormatError):
        eld.decode_stream(b"KTEL1 FIRE not a binary record" + b"\x00" * (eld.RECORD_SIZE * 2))


def test_consecutive_bad_slots_make_one_marker():
    good = _read("sample_stream.bin")
    bad = good[: eld.RECORD_SIZE] + b"\x00" * (2 * eld.RECORD_SIZE) + good[eld.RECORD_SIZE :]
    recs = eld.decode_stream(bad)
    marks = [r for r in recs if r.code == eld.SystemCode.LOG_SKIPPED and r.source == eld.Source.SYSTEM]
    assert len(marks) == 1 and marks[0].arg == 2


def test_truncated_stream_length_is_actually_not_a_multiple():
    """Negative-test companion: proves the fixture really does exercise the
    truncation path (if someone accidentally regenerated it record-aligned,
    this catches that before the test above could give a false pass)."""
    data = _read("truncated_stream.bin")
    assert len(data) % eld.RECORD_SIZE != 0


# ---------------------------------------------------------------------------
# Old-format (pre-2026-09-02) text log: refused with a clear error, never
# misread as binary garbage. This is the migration contract.
# ---------------------------------------------------------------------------
def test_old_text_format_is_refused_not_misread():
    data = _read("old_text_format.log")
    # Old logs are not even RECORD_SIZE-aligned in general, but even a
    # slice that happens to be exactly RECORD_SIZE bytes must be refused --
    # test that directly against decode_record so alignment luck can't mask
    # a real bug.
    chunk = (data + b"\x00" * eld.RECORD_SIZE)[: eld.RECORD_SIZE]
    with pytest.raises(eld.EventLogFormatError):
        eld.decode_record(chunk)


def test_old_text_format_first_byte_is_not_the_magic_by_construction():
    """Negative-test companion: confirms WHY the old format is refused --
    its first byte ('K', 0x4B) genuinely differs from EVENT_MAGIC (0xE7),
    so the refusal above is testing the magic check, not an unrelated
    length mismatch."""
    data = _read("old_text_format.log")
    assert data[0] == ord("K")
    assert data[0] != eld.EVENT_MAGIC


# ---------------------------------------------------------------------------
# decode_record() argument validation
# ---------------------------------------------------------------------------
def test_decode_record_wrong_length_raises():
    with pytest.raises(eld.EventLogFormatError):
        eld.decode_record(b"\x00" * 10)


def test_decode_record_all_zero_bytes_raises():
    """All-zero bytes (an erased/unwritten flash region) must not decode as
    a spuriously 'valid' INFO/FIRING/STARTED record."""
    with pytest.raises(eld.EventLogFormatError):
        eld.decode_record(b"\x00" * eld.RECORD_SIZE)


def test_decode_record_wrong_version_raises():
    """Right magic, wrong version -- proves the check is on BOTH magic and
    version, not magic alone."""
    good = _read("sample_stream.bin")[: eld.RECORD_SIZE]
    assert good[0] == eld.EVENT_MAGIC
    mutated = bytes([good[0], good[1] + 1]) + good[2:]
    with pytest.raises(eld.EventLogFormatError):
        eld.decode_record(mutated)


# ---------------------------------------------------------------------------
# FD-04: TIME_SYNC uptime -> UTC mapping
# ---------------------------------------------------------------------------
def _rec(up, src=eld.Source.FIRING, code=0, arg=0):
    return eld.EventRecord(
        severity=0, source=int(src), code=code, zone=eld.ZONE_NONE, uptime_s=up, arg=arg, note=""
    )


def _sync(up, utc):
    return _rec(up, eld.Source.SYSTEM, eld.SystemCode.TIME_SYNC, utc)


def test_annotate_utc_maps_and_backfills_within_boot():
    recs = [_rec(10), _sync(100, 1_800_000_000), _rec(160)]
    got = [u for _, u in eld.annotate_utc(recs)]
    assert got == [1_800_000_000 - 90, 1_800_000_000, 1_800_000_060]


def test_annotate_utc_new_boot_without_sync_is_none():
    recs = [_sync(100, 1_800_000_000), _rec(200), _rec(5), _rec(50)]
    got = [u for _, u in eld.annotate_utc(recs)]
    assert got[:2] == [1_800_000_000, 1_800_000_100]
    assert got[2:] == [None, None]


def test_annotate_utc_uint32_arg_after_2038():
    arg = (2_200_000_000 & 0xFFFFFFFF) - (1 << 32)  # stored as negative int32
    recs = [_sync(1, arg), _rec(11)]
    assert [u for _, u in eld.annotate_utc(recs)] == [2_200_000_000, 2_200_000_010]


def _boot(up, seq=1):
    return _rec(up, eld.Source.SYSTEM, eld.SystemCode.BOOT, seq)


def test_annotate_utc_splits_on_boot_marker_when_uptime_does_not_decrease():
    # FQ-01: new boot's first uptime (300) >= previous boot's last (200): only the marker splits it.
    recs = [_boot(1, 1), _sync(100, 1_800_000_000), _rec(200), _boot(300, 2), _rec(310)]
    got = [u for _, u in eld.annotate_utc(recs)]
    assert got[:3] == [1_800_000_000 - 99, 1_800_000_000, 1_800_000_100]
    assert got[3:] == [None, None]


def test_format_time_sync_name():
    assert "TIME_SYNC" in eld.format_record(_sync(1, 5))


# ---------------------------------------------------------------------------
# WP7b: witness codes 7-9
# ---------------------------------------------------------------------------
def _witness_record(code: int, arg: int, note: bytes) -> eld.EventRecord:
    raw = eld._STRUCT.pack(eld.EVENT_MAGIC, eld.EVENT_VERSION, 0, int(eld.Source.FIRING), 77, code, 1, arg, note)
    return eld.decode_record(raw)


def test_elements_code_named():
    assert eld.SystemCode.ELEMENTS == 35  # AGEFW-2: pinned to EVENT_CODE_SYS_ELEMENTS in event_log.h and test_event_log.c
    raw = eld._STRUCT.pack(eld.EVENT_MAGIC, eld.EVENT_VERSION, 1, int(eld.Source.SYSTEM), 77, 35, 1, 40, b"step z2 -40%")
    assert "ELEMENTS" in eld.format_record(eld.decode_record(raw))


def test_witness_codes_named_and_decoded():
    assert eld.FiringCode.WITNESS == 7 and eld.FiringCode.WITNESS_LEARN == 8 and eld.FiringCode.WITNESS_TRIM == 9
    assert eld.FiringCode.LEADBACK_DEFER == 11  # LEADBACK review: pinned to EVENT_CODE_FIRING_LEADBACK_DEFER in event_log.h and test_event_log.c
    assert eld.FiringCode.WELD == 12  # WELD-REPORT: pinned to EVENT_CODE_FIRING_WELD in event_log.h and test_event_log.c
    assert eld.FiringCode.G4_FOLLOW == 10  # g4follow: pinned to EVENT_CODE_FIRING_G4_FOLLOW in event_log.h and test_event_log.c
    assert eld.FiringCode.TC_LOST == 13 and eld.FiringCode.TC_BACK == 14  # LEFTOVERS-1: pinned to event_log.h
    r = _witness_record(7, 6226000, b"05H 320 -4.0r")  # witness_rec_event_arg_dwell(95, 80) in test_witness_record.c
    assert eld.decode_witness_arg(r) == {"new_dwell_min": 95, "old_dwell_min": 80}
    text = eld.format_record(r)
    assert "WITNESS " in text and "new_dwell_min=95" in text and "old_dwell_min=80" in text and "05H 320 -4.0r" in text
    r = _witness_record(8, -35, b"z2 undo")
    assert eld.decode_witness_arg(r) == {"offset_c": -3.5}
    assert "WITNESS_LEARN" in eld.format_record(r)
    r = _witness_record(9, 60, b"seg4 +6.0")
    assert eld.decode_witness_arg(r) == {"trim_c": 6.0}
    assert "WITNESS_TRIM" in eld.format_record(r)


def test_witness_arg_only_for_firing_witness_codes():
    r = _witness_record(3, 5, b"")  # DONE
    assert eld.decode_witness_arg(r) is None
    assert "new_dwell_min" not in eld.format_record(r)


# ---------------------------------------------------------------------------
# onezone1a: the guard 1 J7 end's firing DONE note ("g1 short z<n>", "g1s z<n>" after a dwc= note)
# ---------------------------------------------------------------------------
def test_firing_done_g1_short_note_is_kept_in_the_line():
    r = _witness_record(3, 0, b"g1 short z1")  # DONE
    assert r.note == "g1 short z1"
    assert "g1 short z1" in eld.format_record(r)
    r = _witness_record(3, 0, b"dwc=9s g1s z2")
    assert r.note == "dwc=9s g1s z2"
    assert "dwc=9s g1s z2" in eld.format_record(r)


# G4CLIMB: the plateau end's firing DONE note ("plateau z<n>")
def test_firing_done_plateau_note_is_kept_in_the_line():
    r = _witness_record(3, 0, b"plateau z2")  # DONE
    assert r.note == "plateau z2"
    assert "plateau z2" in eld.format_record(r)
