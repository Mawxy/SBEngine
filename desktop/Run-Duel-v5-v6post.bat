@echo off
rem The post's worth by the score: is the engine stronger with it? Two jobs back to back.
rem
rem Job 1. Version 5 against the new build, 10,000 full games, the same deals with seats swapped, scored by
rem        games won, both at 64 deals x 20000 nodes. The only difference is how bids value the post.
rem        About 7 hours. Results: duel-v5-v6post\REPORT.md (updated every 10 games, with the time left).
rem Job 2. Forced-post hands with the new build at the same 91 scores as before, on new deals. Checks the new
rem        table on hands it was not fitted to: at every score the "used estimate" should now sit on the
rem        "actual post worth". Runs until the window is closed; scores take turns, so wherever it stops
rem        they are evenly covered. A few hours is enough. Results: post-data-v6post\REPORT.md
rem
rem Both jobs save as they go. Double-click again to carry on: a finished job 1 is skipped in a few seconds.
rem Do not run another heavy job at the same time: each job uses every core but one.
cd /d "%~dp0"
title Post by the score: version 5 against the new build, then forced-post hands (64 x 20000)

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v6-post-candidate\sbcli.exe (echo versions\v6-post-candidate\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v6-post-candidate\sbcheck.exe (echo versions\v6-post-candidate\sbcheck.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
if not exist table9\met.txt (echo table9\met.txt is missing. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 2: version 5 against the post by the score, 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\v6-post-candidate\sbcli.exe --a-name v5 --b-name v6post --models %MODELS% --bot N+ --games 10000 --dets 64 --nodes 20000 --workers %WORKERS% --dir duel-v5-v6post

echo.
echo ===== Job 2 of 2: forced-post hands with the new build (runs until you close the window) =====
versions\v6-post-candidate\sbcheck.exe post --deals 910000 --pools 1-1,1-2,1-3,1-4,1-5,1-6,1-8,1-10,1-12,1-15,1-20,1-25,1-30,2-2,2-3,2-4,2-5,2-6,2-8,2-10,2-12,2-15,2-20,2-25,2-30,3-3,3-4,3-5,3-6,3-8,3-10,3-12,3-15,3-20,3-25,3-30,4-4,4-5,4-6,4-8,4-10,4-12,4-15,4-20,4-25,4-30,5-5,5-6,5-8,5-10,5-12,5-15,5-20,5-25,5-30,6-6,6-8,6-10,6-12,6-15,6-20,6-25,6-30,8-8,8-10,8-12,8-15,8-20,8-25,8-30,10-10,10-12,10-15,10-20,10-25,10-30,12-12,12-15,12-20,12-25,12-30,15-15,15-20,15-25,15-30,20-20,20-25,20-30,25-25,25-30,30-30 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table9\met.txt --dir post-data-v6post --seed 6

echo.
echo Stopped or finished. Results: duel-v5-v6post\REPORT.md and post-data-v6post\REPORT.md
pause
