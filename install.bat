@echo off
:: Right-click > Run as administrator
setlocal
set "DIR=%ProgramFiles%\WaveXLR-ASIO"
fltmc >nul 2>&1
if errorlevel 1 (
  echo Please right-click install.bat and choose "Run as administrator".
  pause
  exit /b 1
)
cd /d "%~dp0"
if not exist WaveXlrAsio.dll (
  echo WaveXlrAsio.dll is missing. Unzip the whole folder first.
  pause
  exit /b 1
)
if not exist "%DIR%" mkdir "%DIR%"
copy /y WaveXlrAsio.dll "%DIR%\" >nul
if errorlevel 1 (
  echo Could not copy the driver. Close your DAW and try again.
  pause
  exit /b 1
)
"%SystemRoot%\System32\regsvr32.exe" "%DIR%\WaveXlrAsio.dll"
