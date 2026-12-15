@echo off
rem Step 2 test: does planning without the hidden tiles make Flightline stronger?
rem Two duels back to back, 10,000 full games each, the same deals with seats swapped, scored by games won.
rem
rem Job 1. EQUAL TIME, the one that decides. Version 5 as it plays now (64 deals x 20000 nodes) against the
rem        new build with the switch on (SB_PLAN=1), given a smaller search (32 deals x 5000 nodes) so that both
rem        sides take about the same time per play. Both bid with the same search (64 x 20000), so only the
rem        plays differ. The report says how long each side really took.
rem        Results: duel-plan-equal-time\REPORT.md
rem Job 2. SAME SIZE, the one that explains. Both sides 32 deals x 4000 nodes; one side has the switch on and
rem        works out every play (so it takes many times longer). If job 1 shows nothing, this says whether
rem        the idea itself has anything in it.
rem        Results: duel-plan-same-size\REPORT.md
rem
rem Both save as they go and report every 10 games with the time left. Close the window to pause;
rem double-click again to carry on (a finished job 1 is skipped in a few seconds).
rem Do not run another heavy job at the same time: each job uses every core but one.
cd /d "%~dp0"
title Step 2 test: planning without the hidden tiles, against version 5

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v6-candidate\sbcli.exe (echo versions\v6-candidate\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 2: equal time. Version 5 (64 x 20000) against planning (32 x 5000), 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\v6-candidate\sbcli.exe --a-name v5 --b-name plan --models %MODELS% --bot N+ --games 10000 --a-dets 64 --a-nodes 20000 --b-dets 32 --b-nodes 5000 --b-bid-dets 64 --b-bid-nodes 20000 "--b-env" "SB_PLAN=1,SB_PLAN_GROUP=12" --workers %WORKERS% --dir duel-plan-equal-time

echo.
echo ===== Job 2 of 2: same size. Both 32 x 4000, one side planning every play, 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\v6-candidate\sbcli.exe --a-name v5-small --b-name plan-small --models %MODELS% --bot N+ --games 10000 --dets 32 --nodes 4000 "--b-env" "SB_PLAN=1,SB_PLAN_GROUP=12,SB_PLAN_MARGIN=all" --workers %WORKERS% --dir duel-plan-same-size

echo.
echo Stopped or finished. Results: duel-plan-equal-time\REPORT.md and duel-plan-same-size\REPORT.md
pause
