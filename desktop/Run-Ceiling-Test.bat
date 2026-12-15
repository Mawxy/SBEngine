@echo off
rem Ceiling test for reading the opponent's hand: how much would a PERFECT read be worth?
rem The same program plays itself, 64 deals x 20000 nodes. One side is told the other side's tiles exactly
rem (the boneyard's order stays unknown to it); everything else about it is the same. No real reading of
rem bids and plays can do better than this, so these numbers are the most that work could ever win.
rem
rem Job 1. Sees the tiles when it plays (bids as usual).   2,000 games, about 1.5 hours. duel-ceiling-plays\REPORT.md
rem Job 2. Sees the tiles when it bids (plays as usual).   2,000 games, about 1.5 hours. duel-ceiling-bids\REPORT.md
rem
rem Both save as they go. Close the window to pause; double-click again to carry on.
rem Do not run another heavy job at the same time: each job uses every core but one.
cd /d "%~dp0"
title Ceiling test: the engine against itself with the other side's tiles in view

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\see-test\sbcli.exe (echo versions\see-test\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 2: sees the other side's tiles when it plays, 2,000 games =====
node ..\arena\version_duel.mjs --a versions\see-test\sbcli.exe --b versions\see-test\sbcli.exe --a-name usual --b-name sees-plays --models %MODELS% --bot N+ --games 2000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_SEE=plays" --workers %WORKERS% --dir duel-ceiling-plays

echo.
echo ===== Job 2 of 2: sees the other side's tiles when it bids, 2,000 games =====
node ..\arena\version_duel.mjs --a versions\see-test\sbcli.exe --b versions\see-test\sbcli.exe --a-name usual --b-name sees-bids --models %MODELS% --bot N+ --games 2000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_SEE=bids" --workers %WORKERS% --dir duel-ceiling-bids

echo.
echo Stopped or finished. Results: duel-ceiling-plays\REPORT.md and duel-ceiling-bids\REPORT.md
pause
