"""Shared CMake build-dir fixtures for the test_workbench_* tests."""

GOOD = 'set(CMAKE_ASM_COMPILER_ID "GNU")\n'
BAD = 'set(CMAKE_ASM_COMPILER_ID "")\n'


GOOD_C = 'set(CMAKE_C_COMPILER_ID "GNU")\n'
GOOD_CXX = 'set(CMAKE_CXX_COMPILER_ID "GNU")\n'
CACHE = ("CMAKE_CACHE_MAJOR_VERSION:INTERNAL=3\n" "CMAKE_CACHE_MINOR_VERSION:INTERNAL=30\n"
         "CMAKE_CACHE_PATCH_VERSION:INTERNAL=1\n")


def _write_state(build, asm, log_text, c=GOOD_C, cxx=GOOD_CXX, cache=CACHE, dirname="3.30.1"):
    d = build / "CMakeFiles" / dirname
    d.mkdir(parents=True, exist_ok=True)
    (d / "CMakeASMCompiler.cmake").write_text(asm)
    (d / "CMakeCCompiler.cmake").write_text(c)
    (d / "CMakeCXXCompiler.cmake").write_text(cxx)
    (build / "CMakeFiles" / "CMakeConfigureLog.yaml").write_text(log_text)
    (build / "CMakeCache.txt").write_text(cache)
