@echo off
rem Does reading the opponent's plays help against a bot that is not Flightline?
rem Two series against HaviEngine (5d092f9, 1000 ms per move), 10,000 full games each, the same deals in
rem both series (and in each, every deal twice with the seats swapped). Flightline N+, 64 deals x 20000 nodes.
rem
rem Job 1. Version 5 against HaviEngine: the baseline.            Results: havi-v5\REPORT.md
rem Job 2. The new build with reading on (SB_READ=1) and version 5's bids, against HaviEngine.
rem                                                               Results: havi-reads\REPORT.md
rem The choice model was trained on Flightline's own games, so this is the test of whether it reads a
rem different player's plays rightly, wrongly, or not at all. Compare the two win rates.
rem
rem About 3.5 hours each. Both save as they go: close the window to pause, double-click again to carry on.
rem HaviEngine thinks for a fixed TIME, so nothing else heavy may run beside this. If the reading duel
rem (duel-v5-read) is still going, this waits for it to finish before it starts.
cd /d "%~dp0"
title Reading against HaviEngine: version 5, then the new build with reading on

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\read-test\sbcli.exe (echo versions\read-test\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\havi_series.mjs (echo ..\arena\havi_series.mjs is missing. & pause & exit /b 1)
if not exist ..\models\round2-read\read.bin (echo ..\models\round2-read\read.bin is missing. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

:wait
if not exist duel-v5-read\REPORT.md goto go
findstr /c:"10000 of 10000" duel-v5-read\REPORT.md >nul && goto go
echo %time%  The reading duel is still running (duel-v5-read). Waiting for it; checking again in a minute.
timeout /t 60 /nobreak >nul
goto wait
:go
rem A moment for the duel's own window to write its last files.
timeout /t 90 /nobreak >nul

echo.
echo ===== Job 1 of 2: version 5 against HaviEngine, 10,000 games =====
node ..\arena\havi_series.mjs --sbcli versions\v5\sbcli.exe --models ..\models\round2-read --games 10000 --dets 64 --nodes 20000 --havi 5d092f9 --havi-ms 1000 --workers %WORKERS% --dir havi-v5 --bot N+

echo.
echo ===== Job 2 of 2: reading on, against HaviEngine, 10,000 games =====
node ..\arena\havi_series.mjs --sbcli versions\read-test\sbcli.exe --models ..\models\round2-read --games 10000 --dets 64 --nodes 20000 --havi 5d092f9 --havi-ms 1000 --workers %WORKERS% --dir havi-reads --bot N+ "--env" "SB_READ=1,SB_POST=knots"

echo.
echo Stopped or finished. Results: havi-v5\REPORT.md and havi-reads\REPORT.md
pause
