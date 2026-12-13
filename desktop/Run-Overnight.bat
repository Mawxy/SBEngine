@echo off
rem Overnight run, two jobs back to back. Start it and leave it; close the window when you are back.
rem
rem Job 1. Version 4 (table9 compiled in) against version 3 (table6): 10,000 full games, the same deals with
rem        seats swapped, scored by games won. The only difference between the two is the table.
rem        Results: duel-v3-v4\REPORT.md (updated every 10 games, with the time left).
rem Job 2. Forced-post hands with version 4, at 91 scores (every pair of pools from 1,2,3,4,5,6,8,10,12,15,20,25,30).
rem        Every deal is played twice, once with each player holding the post for nothing, and before each deal
rem        both players' engines write down what they think the post is worth. This is the data for learning the
rem        post's worth from the tiles and the score, and it re-measures the post correction for version 4.
rem        It runs until the window is closed. Scores take turns, so wherever it stops they are evenly covered.
rem        Results: post-data-v4\results.csv and REPORT.md.
rem
rem Both jobs save as they go. Double-click again to carry on: a finished job 1 is skipped in a few seconds.
rem Do not run another heavy job at the same time: each job uses every core but one.
cd /d "%~dp0"
title Overnight: v4 against v3, then forced-post hands (64 x 20000)

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v3\sbcli.exe (echo versions\v3\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v4\sbcli.exe (echo versions\v4\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v4\sbcheck.exe (echo versions\v4\sbcheck.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
if not exist table9\met.txt (echo table9\met.txt is missing. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 2: version 4 against version 3, 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v3\sbcli.exe --b versions\v4\sbcli.exe --a-name v3 --b-name v4 --models %MODELS% --bot N+ --games 10000 --dets 64 --nodes 20000 --workers %WORKERS% --dir duel-v3-v4

echo.
echo ===== Job 2 of 2: forced-post hands with version 4 (runs until you close the window) =====
versions\v4\sbcheck.exe post --deals 910000 --pools 1-1,1-2,1-3,1-4,1-5,1-6,1-8,1-10,1-12,1-15,1-20,1-25,1-30,2-2,2-3,2-4,2-5,2-6,2-8,2-10,2-12,2-15,2-20,2-25,2-30,3-3,3-4,3-5,3-6,3-8,3-10,3-12,3-15,3-20,3-25,3-30,4-4,4-5,4-6,4-8,4-10,4-12,4-15,4-20,4-25,4-30,5-5,5-6,5-8,5-10,5-12,5-15,5-20,5-25,5-30,6-6,6-8,6-10,6-12,6-15,6-20,6-25,6-30,8-8,8-10,8-12,8-15,8-20,8-25,8-30,10-10,10-12,10-15,10-20,10-25,10-30,12-12,12-15,12-20,12-25,12-30,15-15,15-20,15-25,15-30,20-20,20-25,20-30,25-25,25-30,30-30 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table9\met.txt --dir post-data-v4 --seed 4

echo.
echo Stopped or finished. Results: duel-v3-v4\REPORT.md and post-data-v4\REPORT.md
pause
