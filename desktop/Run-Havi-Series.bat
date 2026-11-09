@echo off
rem SB Engine (round 2 trained models, app Standard strength) vs the current HaviEngine (5d092f9).
rem 10,000 full games scored by wins. Games come in pairs: same deal, seats swapped.
rem Needs Node.js, and next to this file: sbcli.exe, the arena folder, training2\promoted.
rem Results in havi-series\: REPORT.md (updated every 10 games), games.csv (one line per game),
rem hands.csv (one line per hand: both starting hands, bids, price, leader, lead tile, outcome, chips won)
rem and games.sbg (every game's full record, both hands shown; opens in the app's replay).
rem Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title SB Engine vs HaviEngine, 10,000 games
where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist sbcli.exe (echo sbcli.exe is missing from this folder. & pause & exit /b 1)
if not exist arena\havi_series.mjs (echo arena\havi_series.mjs is missing from this folder. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)

rem Settings. SB Engine's strength is set in nodes, so it plays the same at any speed.
rem HaviEngine thinks for a fixed time, so don't run other heavy jobs (Build-Table, sweeps) at the same time.
set GAMES=10000
set DETS=64
set NODES=30000
set HAVIMS=1000
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo Using %MODELS%, %WORKERS% games at a time.
node arena\havi_series.mjs --sbcli sbcli.exe --models %MODELS% --games %GAMES% --dets %DETS% --nodes %NODES% --havi 5d092f9 --havi-ms %HAVIMS% --workers %WORKERS% --dir havi-series
echo.
echo Stopped or finished. Results: havi-series\REPORT.md
pause
