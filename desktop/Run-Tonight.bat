@echo off
rem Tonight's run, three jobs back to back, about 7 hours in all.
rem
rem Job 1. Version 5 against the post by the score again, 10,000 games, this time with PAIR SEEDS: both games
rem        of a pair search with the same seeds, so the two games stay move for move alike until the versions
rem        really disagree. A pair they never disagree in is an exact split, with no luck in it. When it is
rem        done, every first disagreement is listed with both choices and who won each branch.
rem        Results: duel-v5-v6post-paired\REPORT.md and DIVERGENCES.md (and divergences.csv)
rem Job 2. Ceiling test, plays: the program against itself, one side told the other side's tiles when it plays.
rem        2,000 games. Results: duel-ceiling-plays\REPORT.md
rem Job 3. Ceiling test, bids: the same, told the tiles when it bids. 2,000 games. duel-ceiling-bids\REPORT.md
rem
rem All save as they go. Close the window to pause; double-click again to carry on (finished jobs are skipped).
rem Do not run another heavy job at the same time: each job uses every core but one.
cd /d "%~dp0"
title Tonight: paired duel v5 against the post by the score, then the ceiling test

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\v6-post-candidate\sbcli.exe (echo versions\v6-post-candidate\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\see-test\sbcli.exe (echo versions\see-test\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
if not exist ..\arena\duel_divergences.mjs (echo ..\arena\duel_divergences.mjs is missing. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 3: version 5 against the post by the score, pair seeds, 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\v6-post-candidate\sbcli.exe --a-name v5 --b-name v6post --models %MODELS% --bot N+ --games 10000 --dets 64 --nodes 20000 --pair-seeds --workers %WORKERS% --dir duel-v5-v6post-paired
node ..\arena\duel_divergences.mjs duel-v5-v6post-paired

echo.
echo ===== Job 2 of 3: ceiling test, sees the other side's tiles when it plays, 2,000 games =====
node ..\arena\version_duel.mjs --a versions\see-test\sbcli.exe --b versions\see-test\sbcli.exe --a-name usual --b-name sees-plays --models %MODELS% --bot N+ --games 2000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_SEE=plays" --workers %WORKERS% --dir duel-ceiling-plays

echo.
echo ===== Job 3 of 3: ceiling test, sees the other side's tiles when it bids, 2,000 games =====
node ..\arena\version_duel.mjs --a versions\see-test\sbcli.exe --b versions\see-test\sbcli.exe --a-name usual --b-name sees-bids --models %MODELS% --bot N+ --games 2000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_SEE=bids" --workers %WORKERS% --dir duel-ceiling-bids
node ..\arena\duel_divergences.mjs duel-ceiling-bids

echo.
echo Finished. Results: duel-v5-v6post-paired, duel-ceiling-plays, duel-ceiling-bids (REPORT.md in each)
pause
