@echo off
rem Reading the opponent's plays: is the engine stronger with it?
rem Version 5 against the new build with the switch on (SB_READ=1), 10,000 full games at 64 deals x 20000
rem nodes, the same deals with seats swapped and the same search seeds in both games of a pair.
rem The new build's bids are set back to version 5's (SB_POST=knots), so reading is the only difference:
rem the two games of a pair stay move for move alike until reading changes a play.
rem Both sides load the same models folder (..\models\round2-read: the round 2 models plus the choice
rem model, read.bin). Version 5 does not know that file and ignores it.
rem
rem About 5 hours. Results in duel-v5-read: REPORT.md (updated every 10 games, with the time left) and,
rem at the end, DIVERGENCES.md (where the two first played differently and how those pairs came out).
rem Saves as it goes. Close the window to pause; double-click again to carry on.
rem Do not run another heavy job at the same time: it uses every core but one.
cd /d "%~dp0"
title Reading the opponent's plays: version 5 against the new build, 10,000 games (64 x 20000)

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist versions\read-test\sbcli.exe (echo versions\read-test\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing. & pause & exit /b 1)
if not exist ..\models\round2-read\read.bin (echo ..\models\round2-read\read.bin is missing. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\read-test\sbcli.exe --a-name v5 --b-name reads --models ..\models\round2-read --bot N+ --games 10000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_READ=1,SB_POST=knots" --workers %WORKERS% --dir duel-v5-read
node ..\arena\duel_divergences.mjs duel-v5-read

echo.
echo Stopped or finished. Results: duel-v5-read\REPORT.md and DIVERGENCES.md
pause
