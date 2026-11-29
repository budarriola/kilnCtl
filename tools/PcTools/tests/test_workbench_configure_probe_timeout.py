"""A CMake compiler-probe timeout during configure poisons the cache (empty
compiler id -> bare --script= link options); _cmake_build must discard
CMakeCache.txt/CMakeFiles under the build lock and reconfigure."""

import contextlib
import os

import mcpkit.workbench as workbench

from _workbench_cmake_helpers import BAD, CACHE, GOOD, GOOD_C, GOOD_CXX, _write_state  # noqa: F401


def _setup(tmp_path, monkeypatch, outcomes, fail_on=None, on_lock=None):
    """outcomes[i] True => configure i leaves an empty ASM id (poisoned)."""
    build = tmp_path / "build"
    state = {"held": False, "events": [], "configures": 0, "builds": 0}

    @contextlib.contextmanager
    def fake_lock(key, wait_timeout=None):
        assert not state["held"], "double acquire"
        if on_lock:
            on_lock()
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


def test_missing_compiler_file_is_a_problem(tmp_path):
    _write_state(tmp_path, GOOD, "x\n")
    assert workbench._compiler_id_problem(str(tmp_path)) is None
    for name in ("CMakeASMCompiler.cmake", "CMakeCCompiler.cmake", "CMakeCXXCompiler.cmake"):
        f = tmp_path / "CMakeFiles" / "3.30.1" / name
        saved = f.read_text()
        f.unlink()
        assert name in workbench._compiler_id_problem(str(tmp_path))
        f.write_text(saved)


def test_empty_c_or_cxx_id_is_a_problem(tmp_path):
    _write_state(tmp_path, GOOD, "x\n", c='set(CMAKE_C_COMPILER_ID "")\n')
    assert "CMakeCCompiler.cmake" in workbench._compiler_id_problem(str(tmp_path))
    _write_state(tmp_path, GOOD, "x\n", cxx='set(CMAKE_CXX_COMPILER_ID "")\n')
    assert "CMakeCXXCompiler.cmake" in workbench._compiler_id_problem(str(tmp_path))


def test_unreadable_compiler_file_is_a_problem(tmp_path, monkeypatch):
    _write_state(tmp_path, GOOD, "x\n")
    real_open = open

    def bad_open(path, *a, **k):
        if str(path).endswith("CMakeCXXCompiler.cmake"):
            raise OSError("denied")
        return real_open(path, *a, **k)

    monkeypatch.setattr("builtins.open", bad_open)
    assert "(unreadable)" in workbench._compiler_id_problem(str(tmp_path))


def test_only_cache_version_dir_is_checked_and_unreadable_version_is_problem(tmp_path):
    _write_state(tmp_path, GOOD, "x\n")
    other = tmp_path / "CMakeFiles" / "9.9.9"
    other.mkdir()
    (other / "CMakeASMCompiler.cmake").write_text(BAD)
    assert workbench._compiler_id_problem(str(tmp_path)) is None
    (tmp_path / "CMakeCache.txt").write_text("x\n")
    assert "version unreadable" in workbench._compiler_id_problem(str(tmp_path))


def test_suffixed_version_dir_is_accepted(tmp_path):
    _write_state(tmp_path, GOOD, "x\n", dirname="3.30.1-rc1")
    assert workbench._compiler_id_problem(str(tmp_path)) is None


def test_ambiguous_suffixed_version_dirs_are_a_problem(tmp_path):
    _write_state(tmp_path, GOOD, "x\n", dirname="3.30.1-rc1")
    _write_state(tmp_path, GOOD, "x\n", dirname="3.30.1-gabcd")
    assert "ambiguous" in workbench._compiler_id_problem(str(tmp_path))


def test_no_matching_version_dir_is_a_problem(tmp_path):
    _write_state(tmp_path, GOOD, "x\n", dirname="9.9.9")
    assert "CMakeFiles/3.30.1 (no such version dir)" in workbench._compiler_id_problem(str(tmp_path))


def test_exact_version_dir_preferred_over_suffixed(tmp_path):
    _write_state(tmp_path, GOOD, "x\n")
    _write_state(tmp_path, BAD, "x\n", dirname="3.30.1-rc1")
    _write_state(tmp_path, BAD, "x\n", dirname="3.30.1-gabcd")
    assert workbench._compiler_id_problem(str(tmp_path)) is None


def test_recheck_inside_lock_skips_configure(tmp_path, monkeypatch):
    build_holder = {}

    def become_good():
        _write_state(build_holder["b"], GOOD, "ok\n")

    build = tmp_path / "build"
    build_holder["b"] = build
    build, st = _setup(tmp_path, monkeypatch, [], on_lock=become_good)
    out = _go(tmp_path, build)
    assert st["configures"] == 0 and st["builds"] == 1
    assert "saftyfw: OK" in out


def test_lock_contention_message(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [False])

    @contextlib.contextmanager
    def boom(key, wait_timeout=None):
        raise workbench.BuildLockTimeout("res", 1.0, "held by pid 1")
        yield

    monkeypatch.setattr(workbench, "build_lock", boom)
    out = _go(tmp_path, build)
    assert "FAILED (lock contention)" in out and "held by pid 1" in out
    assert st["configures"] == 0 and st["builds"] == 0


def test_removal_that_leaves_files_is_explicit_error(tmp_path, monkeypatch):
    _write_state(tmp_path, BAD, "x\n")
    monkeypatch.setattr(workbench.shutil, "rmtree", lambda *a, **k: None)
    monkeypatch.setattr(workbench.os, "remove", lambda *a, **k: None)
    err = workbench._remove_poisoned_cache(str(tmp_path))
    assert err and "could not remove" in err


def test_poisoned_cmakefiles_without_cache_is_removed(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [False])
    _write_state(build, BAD, "x\n")
    (build / "CMakeCache.txt").unlink()
    _go(tmp_path, build)
    assert st["events"] == ["rm"] and st["configures"] == 1


def test_configure_that_never_verifies_is_error(tmp_path, monkeypatch):
    build, st = _setup(tmp_path, monkeypatch, [False])
    monkeypatch.setattr(workbench, "_CONFIGURE_PROBE_ATTEMPTS", 0)
    out = _go(tmp_path, build)
    assert "loop ended without a verified configure" in out and st["builds"] == 0
