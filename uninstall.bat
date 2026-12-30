@echo off
:: Right-click > Run as administrator. Close your DAW first.
"%SystemRoot%\System32\regsvr32.exe" /u "%ProgramFiles%\WaveXLR-ASIO\WaveXlrAsio.dll"
del /q "%ProgramFiles%\WaveXLR-ASIO\WaveXlrAsio.dll"
