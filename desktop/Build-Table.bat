@echo off
rem New match equity table: hands from every score with the equity engine, 2 rounds.
rem Put this and sbtable.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: table\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity table build (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
sbtable.exe --hands 60000 --rounds 2 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --dir table
echo.
echo Stopped or finished. Results: table\REPORT.md
pause
