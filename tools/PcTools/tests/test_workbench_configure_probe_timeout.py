"""A CMake compiler-probe timeout during configure poisons the cache (empty
ASM compiler id -> bare --script= link options); _cmake_build must discard it
and reconfigure."""

import os

import mcpkit.workbench as workbench


def _setup(tmp_path, monkeypatch, timeouts):
    build = tmp_path / "build"
    calls = []

    def fake_run_locked(tag, key, argv, **kw):
        calls.append(tag)
        if tag.endswith("-configure"):
            log = build / "CMakeFiles"
            log.mkdir(parents=True, exist_ok=True)
            bad = timeouts[len([c for c in calls if c.endswith("-configure")]) - 1]
            (log / "CMakeConfigureLog.yaml").write_text(
                'terminated after 10 s due to timeout.\n' if bad else 'ok\n')
            (build / "CMakeCache.txt").write_text("x\n")
            return f"{tag}: OK in 1s"
        return f"{tag}: OK in 1s"

    monkeypatch.setattr(workbench, "_run_locked", fake_run_locked)
    import mcpkit.pico_sdk as ps
    monkeypatch.setattr(ps, "resolve_pico_sdk_path", lambda *a, **k: "C:/sdk")
    return build, calls


def test_probe_timeout_retries_then_builds(tmp_path, monkeypatch):
    build, calls = _setup(tmp_path, monkeypatch, [True, False])
    out = workbench._cmake_build("saftyfw", str(build), 0, source_dir=str(tmp_path))
    assert calls.count("saftyfw-configure") == 2
    assert "saftyfw: OK" in out


def test_probe_timeout_every_attempt_fails_without_building(tmp_path, monkeypatch):
    build, calls = _setup(tmp_path, monkeypatch, [True, True, True])
    out = workbench._cmake_build("saftyfw", str(build), 0, source_dir=str(tmp_path))
    assert "probe timed out" in out
    assert "saftyfw" not in calls
    assert not os.path.exists(build)
