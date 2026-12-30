# check_kilnfw_cmake_git_depend.ps1 -- F1 (OTA-A review): firmware/KilnFW/CMakeLists.txt must make this repo's git HEAD,
# the ref HEAD names and packed-refs CMake configure inputs. KILN_CONFIGURED_PROJECT_VER is cached at configure
# time and gen_build_info.cmake fails the build as "stale PROJECT_VER" when HEAD moved; without these inputs every
# rebuild after a commit in an existing build dir dies on that FATAL. (Proven end to end 2026-12-19: build, empty
# commit, build again -> OK with the semver naming the new commit.) Exit 0 PASS, 1 FAIL.
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cm = Get-Content -Raw -LiteralPath (Join-Path $root 'firmware/KilnFW/CMakeLists.txt')
$bad = @()
if ($cm -notmatch 'set_property\(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "\$\{_kiln_gpath\}"\)') { $bad += 'HEAD / packed-refs configure dependency missing' }
if ($cm -notmatch 'set_property\(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "\$\{_kiln_refpath\}"\)') { $bad += 'configure dependency on the ref HEAD names missing' }
if ($cm -notmatch 'rev-parse --git-path "\$\{_kiln_gp\}"' -or $cm -notmatch '"HEAD" "packed-refs"') { $bad += 'git --git-path lookup of HEAD and packed-refs missing' }
if ($cm -notmatch 'symbolic-ref -q HEAD') { $bad += 'symbolic-ref lookup (branch ref) missing' }
$gb = Get-Content -Raw -LiteralPath (Join-Path $root 'firmware/KilnFW/App/drivers/gen_build_info.cmake')
if ($gb -notmatch "build_kilnfw\(target='reconfigure'\)") { $bad += "stale PROJECT_VER message no longer names build_kilnfw(target='reconfigure')" }
if ($bad.Count) { $bad | ForEach-Object { Write-Host "FAIL: $_" }; exit 1 }
Write-Host 'PASS: KilnFW CMake reconfigures on git HEAD/ref/packed-refs changes; the stale-PROJECT_VER backstop names the reconfigure target'
exit 0
