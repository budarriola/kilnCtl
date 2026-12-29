# Builds the LCD preview program into tools\ui_preview\lcd\build\lcd_preview.exe (ignored folder).
# Same compiler as build_host_tests.ps1 (MSVC Build Tools, found through vcvarsall). Installs nothing.
# Usage: powershell -ExecutionPolicy Bypass -File build_lcd.ps1 [-Clean]
# Exit code 0 = built (or already built when called by start_preview.cmd, which only calls it when the exe is missing).
# A failed build prints one plain sentence and exits 1; the web pages of the preview still work without the LCD.
param([switch]$Clean)
$ErrorActionPreference = "Stop"
$here = $PSScriptRoot
$why = Join-Path $here "build\why_not.txt"
try {
if (-not (Test-Path (Join-Path $here "..\..\..\firmware\KilnFW\components\lvgl\src"))) { throw "the lvgl source is missing (run: git submodule update --init firmware/KilnFW/components/lvgl)" }
. (Join-Path $here "..\..\build_gate.ps1")
$vcvars = "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat"
if (-not (Test-Path $vcvars)) { throw "vcvarsall.bat not found at $vcvars (same path build_host_tests.ps1 uses)" }
Import-KilnVcvarsEnv -Vcvars $vcvars
$fw = (Resolve-Path (Join-Path $here "..\..\..\firmware\KilnFW")).Path
$d = "$fw\App\drivers"; $hw = (Resolve-Path "$fw\..\hwAbstraction").Path
$lv = "$fw\components\lvgl"
$build = Join-Path $here "build"
if ($Clean -and (Test-Path $build)) { Remove-Item -Recurse -Force $build }
$lvOut = "$build\lvgl"; $uiOut = "$build\ui"; $exe = "$build\lcd_preview.exe"
New-Item -ItemType Directory -Force $lvOut, $uiOut | Out-Null
$sw = [Diagnostics.Stopwatch]::StartNew()
function Write-Rsp($path, $lines) { [IO.File]::WriteAllLines($path, $lines, (New-Object Text.UTF8Encoding($false))) }

# ---- LVGL with the firmware's own settings (shim\lv_sdkconfig.h = CONFIG_LV_* snapshot) ----
$lvLib = "$lvOut\lvgl.lib"
$cfgStamp = (Get-Item "$here\shim\lv_sdkconfig.h").LastWriteTimeUtc
if (-not (Test-Path $lvLib) -or (Get-Item $lvLib).LastWriteTimeUtc -lt $cfgStamp) {
    $lvSrc = Get-ChildItem "$lv\src" -Recurse -Filter *.c | Where-Object {
        $p = $_.FullName.Substring((Resolve-Path "$lv\src").Path.Length + 1)
        -not ($p -match '^(drivers|osal\\(?!lv_os_none\.c|lv_os\.c)|stdlib\\(clib|micropython|rtthread|uefi)|libs\\(?!qrcode|tjpgd|bin_decoder)|draw\\(nxp|renesas|dma2d|sdl|opengles|eve|nema_gfx|vg_lite|espressif|arm2d|nanovg)|others\\(?!observer)|debugging|themes\\mono)') -and -not ($p -match 'asm|helium|neon') }
    $l = @("/nologo", "/c", "/MP", "/O1", "/W0", "/DLV_CONF_KCONFIG_EXTERNAL_INCLUDE=<lv_sdkconfig.h>", "/Fo:`"$lvOut\\`"",
           "/I`"$here\shim`"", "/I`"$lv`"", "/I`"$lv\src`"") + ($lvSrc | ForEach-Object { "`"$($_.FullName)`"" })
    Write-Rsp "$lvOut\lvgl.rsp" $l
    & cl "@$lvOut\lvgl.rsp" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "LVGL compile failed" }
    if (Test-Path $lvLib) { Remove-Item $lvLib }
    & lib /nologo "/OUT:$lvLib" "$lvOut\*.obj" | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "lib failed" }
}

# ---- UI sources (unchanged, straight from App\drivers\ui) + stand-ins ----
$uiSkip = 'lvgl_port.c', 'lvgl_mem_psram.c', 'screen_idle.c', 'ui_worker.c'   # replaced by host_port.c / standins
$uiSrc = Get-ChildItem "$d\ui" -Filter *.c | Where-Object { $_.Name -notin $uiSkip }
$extra = Get-Content "$here\extra_sources.txt" | Where-Object { $_ -and -not $_.StartsWith("#") } | ForEach-Object { Join-Path $fw $_ }
$mine = Get-ChildItem $here -Filter *.c
$inc = @("$here\shim", "$fw\App\test\stubs", "$lv", "$lv\src", "$d", "$d\bridge", "$d\common", "$d\control", "$d\http", "$d\hw", "$d\net", "$d\owners",
         "$d\persist", "$d\safety", "$d\sim", "$d\ui", "$d\update", "$hw\esp\spi", "$hw\esp\i2c", "$hw\esp\uart", "$hw\interface", "$hw\host",
         "$hw\esp\common", "$fw\..\CommonFW\include") | ForEach-Object { "/I`"$_`"" }
$l = @("/nologo", "/c", "/MP", "/O2", "/W3", "/we4013", "/EHsc", "/std:c11", "/experimental:c11atomics", "/FIpreview_prelude.h",
       "/DLV_CONF_KCONFIG_EXTERNAL_INCLUDE=<lv_sdkconfig.h>", "/D_CRT_SECURE_NO_WARNINGS", "/Fo:`"$uiOut\\`"") + $inc +
     (@($uiSrc) + @($mine) | ForEach-Object { "`"$($_.FullName)`"" }) + ($extra | ForEach-Object { "`"$_`"" })
Write-Rsp "$uiOut\ui.rsp" $l
& cl "@$uiOut\ui.rsp" | Where-Object { $_ -match "error|warning C4013" }
if ($LASTEXITCODE -ne 0) { throw "UI compile failed" }
$want = @($uiSrc) + @($mine) + @($extra | ForEach-Object { Get-Item $_ }) | ForEach-Object { [IO.Path]::GetFileNameWithoutExtension($_.Name) }
Get-ChildItem "$uiOut\*.obj" | Where-Object { $_.BaseName -notin $want } | Remove-Item
$objs = Get-ChildItem "$uiOut\*.obj"

if (Test-Path $exe) {
    # a running lcd_preview.exe locks the file: the link would fail and the old program would still be there to be reported as built
    try { Remove-Item -Force $exe -ErrorAction Stop } catch { throw "the old lcd_preview.exe is in use (close the LCD preview window and build again)" }
}
Write-Rsp "$uiOut\link.rsp" (@("/nologo", "/OUT:`"$exe`"", "`"$lvLib`"") + ($objs | ForEach-Object { "`"$($_.FullName)`"" }) + @("/SUBSYSTEM:CONSOLE"))
& link "@$uiOut\link.rsp" 2>&1 | Where-Object { $_ -match "LNK" } | ForEach-Object { $_ -replace '^.*?: ', '' } | Sort-Object -Unique
if ($LASTEXITCODE -ne 0 -or -not (Test-Path $exe)) { throw "link failed (see the messages above; a running lcd_preview.exe keeps the file locked)" }
Remove-Item -Force $why -ErrorAction SilentlyContinue
"built $exe in $([int]$sw.Elapsed.TotalSeconds) s"
} catch {
    $msg = "The LCD picture is not shown because it could not be built: $($_.Exception.Message)"
    New-Item -ItemType Directory -Force (Join-Path $here "build") | Out-Null
    Set-Content -Path $why -Value $msg -Encoding ASCII
    Write-Host $msg
    Write-Host "It needs the Visual Studio Build Tools that the firmware host tests use. The web pages still work without it."
    exit 1
}
