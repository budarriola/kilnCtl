"""A CMake compiler-probe timeout during configure poisons the cache (empty
compiler id -> bare --script= link options); _cmake_build must discard
CMakeCache.txt/CMakeFiles under the build lock and reconfigure."""

import contextlib
import os

import mcpkit.workbench as workbench

GOOD = 'set(CMAKE_ASM_COMPILER_ID "GNU")\n'
BAD = 'set(CMAKE_ASM_COMPILER_ID "")\n'


def _write_state(build, asm, log_text):
    d = build / "CMakeFiles" / "3.30"
    d.mkdir(parents=True, exist_ok=True)
    (d / "CMakeASMCompiler.cmake").write_text(asm)
    (build / "CMakeFiles" / "CMakeConfigureLog.yaml").write_text(log_text)
    (build / "CMakeCache.txt").write_text("x\n")


def _setup(tmp_path, monkeypatch, outcomes, fail_on=None):
    """outcomes[i] True => configure i leaves an empty ASM id (poisoned)."""
    build = tmp_path / "build"
    state = {"held": False, "events": [], "configures": 0, "builds": 0}

    @contextlib.contextmanager
    def fake_lock(key, wait_timeout=None):
        assert not state["held"], "double acquire"
        state["held"] = True
        try:
            yield
        finally:
            state["held"] = False

    def fake_run(tag, argv, **kw):
        assert state["held"], "configure must run under the build lock"
        state["configures"] += 1
        n = state["configures"]
        if fail_on == n:
            return f"{tag}: FAILED rc=1"
        bad = outcomes[n - 1]
        _write_state(build, BAD if bad else GOOD,
                     "terminated after 10 s due to timeout.\n" if bad else "ok\n")
        return f"{tag}: OK in 1s"

    def fake_run_locked(tag, key, argv, **kw):
        assert not state["held"], "build step must take the lock itself"
        state["builds"] += 1
        return f"{tag}: OK in 1s"

    real_rm = workbench._remove_poisoned_cache

    def rm(bd):
        assert state["held"], "removal must hold the build lock"
        state["events"].append("rm")
        return real_rm(bd)

    monkeypatch.setattr(workbench, "build_lock", fake_lock)
    monkeypatch.setattr(workbench, "_run", fake_run)
    monkeypatch.setattr(workbench, "_run_locked", fake_run_locked)
    monkeypatch.setattr(workbench, "_remove_poisoned_cache", rm)
    import mcpkit.pico_sdk as ps
    monkeypatch.setattr(ps, "resolve_pico_sdk_path", lambda *a, **k: "C:/sdk")
    return build, state


def _go(tmp_path, build):
    return workbench._cmake_build("saftyfw", str(build), 0, source_dir=str(tmp_path))


def test_probe_timeout_retries_then_builds(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [True, False])
    out = _go(tmp_path, build)
    assert st["configures"] == 2 and st["builds"] == 1
    assert st["events"] == ["rm"]
    assert "saftyfw: OK" in out


def test_all_attempts_fail_exactly_three_configures(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [True, True, True, True])
    out = _go(tmp_path, build)
    assert st["configures"] == 3
    assert "probe timed out" in out
    assert st["builds"] == 0
    assert not (build / "CMakeCache.txt").exists()
    assert not (build / "CMakeFiles").exists()


def test_configure_failure_on_retry_returns_immediately(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [True, False], fail_on=2)
    out = _go(tmp_path, build)
    assert st["configures"] == 2 and st["builds"] == 0
    assert "FAILED rc=1" in out


def test_stale_log_timeout_with_valid_id_does_not_retry(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [False])
    orig = workbench._run

    def run(tag, argv, **kw):
        out = orig(tag, argv, **kw)
        (build / "CMakeFiles" / "CMakeConfigureLog.yaml").write_text(
            "old: terminated after 10 s due to timeout.\n")
        return out

    monkeypatch.setattr(workbench, "_run", run)
    _go(tmp_path, build)
    assert st["configures"] == 1 and st["builds"] == 1 and st["events"] == []


def test_existing_poisoned_dir_repaired_before_build(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [False])
    _write_state(build, BAD, "x\n")
    out = _go(tmp_path, build)
    assert st["events"] == ["rm"] and st["configures"] == 1 and st["builds"] == 1
    assert "saftyfw: OK" in out


def test_healthy_existing_dir_skips_configure_and_lock(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [])
    _write_state(build, GOOD, "x\n")
    _go(tmp_path, build)
    assert st["configures"] == 0 and st["builds"] == 1


def test_removal_failure_is_explicit_error(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [True, False])
    monkeypatch.setattr(workbench, "_remove_poisoned_cache", lambda bd: "could not remove X")
    out = _go(tmp_path, build)
    assert "could not remove" in out and st["builds"] == 0


def test_remove_only_touches_cache_and_cmakefiles(tmp_path):
    (tmp_path / "keep.txt").write_text("k")
    _write_state(tmp_path, BAD, "x\n")
    assert workbench._remove_poisoned_cache(str(tmp_path)) is None
    assert (tmp_path / "keep.txt").exists()
    assert not (tmp_path / "CMakeCache.txt").exists()
    assert not (tmp_path / "CMakeFiles").exists()
