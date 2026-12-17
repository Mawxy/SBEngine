@echo off
rem Tonight's run (2026-12-16): three tests of reading the opponent's plays, four jobs back to back,
rem about 17 hours in all. All Flightline N+, 64 deals x 20000 nodes, 10,000 games each.
rem
rem Test 1. Does reading help against a bot that is not Flightline? Two series against HaviEngine
rem         (5d092f9, 1000 ms per move) on the same deals. About 3.5 hours each.
rem   Job 1. Version 5 against HaviEngine, the baseline.          Results: havi-v5\REPORT.md
rem   Job 2. Reading on, version 5's bids, against HaviEngine.    Results: havi-reads\REPORT.md
rem         Compare the two win rates: a gap of about 1.2 points or more is real.
rem Test 2. The version 6 candidate against version 5: reading AND the post by the score together,
rem         which have each won or held alone but never played together. Pair seeds. About 5 hours.
rem   Job 3.                                                      Results: duel-v5-v6cand\REPORT.md
rem Test 3. Can an opponent who plays off-model hurt us? Both sides make a random legal play at 10%
rem         of their choices; one side reads the other's plays, the other does not. Reading alone won
rem         53.4% when nobody played at random. If it wins about as much here, noise in the opponent's
rem         plays does not fool it. Pair seeds. About 5 hours.
rem   Job 4.                                                      Results: duel-tricky\REPORT.md
rem
rem All save as they go. Close the window to pause; double-click again to carry on (finished jobs are
rem skipped in a few seconds). HaviEngine thinks for a fixed TIME, so run nothing else heavy beside this.
cd /d "%~dp0"
title Tonight: reading against HaviEngine, the version 6 candidate, and the tricky opponent

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
for %%F in (versions\v5\sbcli.exe versions\read-test\sbcli.exe versions\trick-test\sbcli.exe ..\arena\havi_series.mjs ..\arena\version_duel.mjs ..\arena\duel_divergences.mjs ..\models\round2-read\read.bin) do if not exist %%F (echo %%F is missing. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1
set MODELS=..\models\round2-read

echo.
echo ===== Job 1 of 4: version 5 against HaviEngine, 10,000 games =====
node ..\arena\havi_series.mjs --sbcli versions\v5\sbcli.exe --models %MODELS% --games 10000 --dets 64 --nodes 20000 --havi 5d092f9 --havi-ms 1000 --workers %WORKERS% --dir havi-v5 --bot N+

echo.
echo ===== Job 2 of 4: reading on, against HaviEngine, 10,000 games =====
node ..\arena\havi_series.mjs --sbcli versions\read-test\sbcli.exe --models %MODELS% --games 10000 --dets 64 --nodes 20000 --havi 5d092f9 --havi-ms 1000 --workers %WORKERS% --dir havi-reads --bot N+ "--env" "SB_READ=1,SB_POST=knots"

echo.
echo ===== Job 3 of 4: version 5 against the version 6 candidate (reading and the post by the score), 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v5\sbcli.exe --b versions\read-test\sbcli.exe --a-name v5 --b-name v6cand --models %MODELS% --bot N+ --games 10000 --dets 64 --nodes 20000 --pair-seeds "--b-env" "SB_READ=1" --workers %WORKERS% --dir duel-v5-v6cand
node ..\arena\duel_divergences.mjs duel-v5-v6cand

echo.
echo ===== Job 4 of 4: both sides play at random 10%% of the time; one of them reads. 10,000 games =====
node ..\arena\version_duel.mjs --a versions\trick-test\sbcli.exe --b versions\trick-test\sbcli.exe --a-name tricky --b-name tricky-reads --models %MODELS% --bot N+ --games 10000 --dets 64 --nodes 20000 --pair-seeds "--a-env" "SB_TRICK=10,SB_POST=knots" "--b-env" "SB_TRICK=10,SB_POST=knots,SB_READ=1" --workers %WORKERS% --dir duel-tricky
node ..\arena\duel_divergences.mjs duel-tricky

echo.
echo Finished. Results: havi-v5, havi-reads, duel-v5-v6cand, duel-tricky (REPORT.md in each)
pause
