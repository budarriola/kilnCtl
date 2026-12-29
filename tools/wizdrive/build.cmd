@echo off
rem WIZDRIVE proposal: builds the loopback host front (test_wizdrive_host.c) on the real handlers. Needs one prior
rem `build_host_tests.ps1 -Only backup_real_stores` (it writes host_tests_common_flags.rsp). Usage: build.cmd <out dir>
rem Run:  wizdrive_host.exe <settings dir> <port> <drivers\http dir> [fill<N>]   (127.0.0.1 only)
setlocal enabledelayedexpansion
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x64 >nul
set ROOT=%~dp0..\..
set T=%ROOT%\firmware\KilnFW\App\test
set D=%ROOT%\firmware\KilnFW\App\drivers
set H=%ROOT%\firmware\hwAbstraction
set OUT=%1
set RSP=%2
if "%RSP%"=="" set RSP=%T%\build\host_tests_common_flags.rsp
mkdir %OUT%\obj 2>nul
mkdir %OUT%\shim 2>nul
echo #include ^<string.h^>> %OUT%\shim\strings.h
echo #define strcasecmp _stricmp>> %OUT%\shim\strings.h
if exist %OUT%\srcs.rsp del %OUT%\srcs.rsp
for /f %%f in (%~dp0srcs.txt) do echo %D%\%%f>> %OUT%\srcs.rsp
cl /MP /I%OUT%\shim @%RSP% /std:c11 /experimental:c11atomics /FI%T%\backup_real_stores_prefix.h /Fo:%OUT%\obj\ /Fe:%OUT%\wizdrive_host.exe %T%\test_wizdrive_host.c %T%\wizdrive_time_sync.c %T%\wizdrive_dash_exec.c %T%\wizdrive_pico_fake.c %T%\wizdrive_autotune.c @%OUT%\srcs.rsp %H%\host\fake_kv.c %H%\host\fake_time.c %H%\host\fake_sysinfo.c %H%\common\hal_status.c %H%\esp\common\hal_esp_common.c %ROOT%\firmware\CommonFW\src\kiln_crc32.c ws2_32.lib
