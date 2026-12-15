"""build_job_status compacts a clean OK report and never compacts a failure (owner 2026-12-15 token saver)."""

from mcpkit import workbench

OK_REPORT = """build-job 2f134cab (kilnfw-build): OK after 124.5s
artifacts:
  C:\\wt\\x\\firmware\\KilnFW\\build\\KilnCtrl.bin: 3475536 bytes, modified 768s ago
  C:\\wt\\x\\firmware\\SaftyFW\\build\\SaftyFW_slotA.bin: 150984 bytes, modified 890s ago
--
saftyfw: OK in 1.4s (12 log lines)
full log: C:\\Users\\u\\AppData\\Local\\Temp\\kilnctl-builds\\saftyfw-1.log
--
[1/11] Checking bootloader/flash_layout.h agrees with app_slot.ld.in
[9/11] Linking CXX executable SaftyFW.elf

kilnfw-build: OK in 123.0s (381 log lines)
full log: C:\\Users\\u\\AppData\\Local\\Temp\\kilnctl-builds\\kilnfw-build-1.log
--
'default 0' is not a valid bool value (only 'y' and 'n' are allowed). Value is
[218/221] Linking CXX executable KilnCtrl.elf
esptool v5.3.1
Warning: 1/2 app partitions are too small for binary KilnCtrl.bin size 0x350850:
  - Part 'recovery' 0/0 @ 0xa10000 size 0x1e0000 (overflow 0x170850)
Project build complete. To flash, run:
 idf.py flash
 python -m esptool --chip esp32s3 -b 460800 write-flash "@flash_args\""""

FAILED_REPORT = OK_REPORT.replace("OK after", "FAILED after").replace(
    "kilnfw-build: OK in", "kilnfw-build: FAILED in")


def _status(monkeypatch, text, **kw):
    monkeypatch.setattr(workbench.build_jobs, "job_status", lambda job_id, wait_s: text)
    return workbench.build_job_status("2f134cab", **kw)


def test_ok_report_is_compacted(monkeypatch):
    out = _status(monkeypatch, OK_REPORT)
    assert out.startswith("build-job 2f134cab (kilnfw-build): OK after")
    assert "KilnCtrl.bin: 3475536 bytes" in out
    assert "saftyfw: OK in 1.4s" in out and "kilnfw-build: OK in 123.0s" in out
    assert out.count("full log:") == 2
    assert "Warning: 1/2 app partitions" in out
    assert "Linking CXX executable" not in out
    assert "esptool" not in out
    assert len(out.splitlines()) <= len(OK_REPORT.splitlines()) // 2


def test_verbose_returns_whole_report(monkeypatch):
    assert _status(monkeypatch, OK_REPORT, verbose=True) == OK_REPORT


def test_failed_report_is_never_compacted(monkeypatch):
    assert _status(monkeypatch, FAILED_REPORT) == FAILED_REPORT


def test_running_report_is_never_compacted(monkeypatch):
    running = "build-job 2f134cab (kilnfw-build): RUNNING after 5.0s\nstill running; call build_job_status again"
    assert _status(monkeypatch, running) == running
