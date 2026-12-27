@echo off
title FCEUmm-PS2 Box Art Downloader
echo Starting NES box art download for G:\FCEUMM\NES ...
echo Saving covers to G:\FCEUMM\art ...
echo.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0download_art.ps1" -RomsDir "G:\FCEUMM\NES" -ArtDir "G:\FCEUMM\art"
echo.
pause
