@echo off
rem Starts the kiln UI preview and opens it in your browser. Close this window to stop it.
cd /d "%~dp0"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0lcd\lcd_is_stale.ps1"
if %errorlevel%==1 (
  echo Building the LCD picture: the program is missing or older than the project sources. This can take a few minutes; the web pages start afterwards.
  powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0lcd\build_lcd.ps1"
)
where py >nul 2>nul
if %errorlevel%==0 (py -3 serve.py) else (python serve.py)
if errorlevel 1 pause
