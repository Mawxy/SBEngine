@echo off
rem Teach the reading model (read.bin) how Bonecrusher chooses its plays, check that it worked, then
rem play the long tests with it. Double-click and leave it.
rem
rem Job 1. Training and the gate, a few minutes. From the current model (..\models\round2-read), on
rem        Bonecrusher's plays in the two BotArena records of 2026-12-22 (700 games). Tested on games
rem        it was not trained on. If it does not predict Bonecrusher's plays clearly better, this STOPS
rem        and the long tests are not played.  Results: train-bonecrusher\REPORT.md
rem        The new model goes to ..\models\round2-read-bc. round2-read is not touched.
rem Job 2. Version 6 against version 6 with the new model, 10,000 games, 64 deals x 20000 nodes, pair
rem        seeds. About 5 hours.  Results: duel-v6-v6bc\REPORT.md and DIVERGENCES.md
rem        A safety check: both sides play like Flightline, so level is good and a small loss is the
rem        price of the fit. It says nothing about Bonecrusher.
rem Job 3. Version 6 with the new model against HaviEngine, 10,000 games. About 3.5 hours.
rem        Results: havi-reads-bc\REPORT.md. Compare with 82.3% (81.6 to 83.1) in havi-reads.
rem
rem HaviEngine thinks for a fixed TIME, so run nothing else heavy beside this (the arena server too).
rem Saves as it goes. Close the window to pause; double-click again to carry on.
cd /d "%~dp0"
title Reading model for Bonecrusher: training, then two long tests

set REC1=botarena-records\2026-12-22-bonecrusher-experimental-vs-flightline-nplus-200g.sbg
set REC2=botarena-records\bonecrusher-experimental-vs-flightline-n-duel-500g.sbg
set DUELS=duel-v5-v6post-paired\games.sbg,duel-deals-64-256\games.sbg,duel-v5-v6post\games.sbg

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist %REC2% (echo The 500-game record is missing. Copy bonecrusher-experimental-vs-flightline-n-duel-500g.sbg into desktop\botarena-records, then run this again. & pause & exit /b 1)
for %%F in (%REC1% versions\read-train\sbread.exe versions\v6\sbcli.exe ..\arena\train_reader.mjs ..\arena\version_duel.mjs ..\arena\duel_divergences.mjs ..\arena\havi_series.mjs ..\arena\havi_adapter_v2.js ..\arena\havi-bundle-5d092f9.js ..\models\round2-read\read.bin ..\models\round2-read\eval.bin ..\models\round2-read\bid.bin ..\models\round2-read\info.bin duel-v5-v6post-paired\games.sbg duel-deals-64-256\games.sbg duel-v5-v6post\games.sbg duel-ceiling-bids\games.sbg) do if not exist %%F (echo %%F is missing. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

echo.
echo ===== Job 1 of 3: training on Bonecrusher's plays, and the gate =====
node ..\arena\train_reader.mjs --sbread versions\read-train\sbread.exe --player Bonecrusher --records "%REC1%,%REC2%" --base ..\models\round2-read --out ..\models\round2-read-bc --mix "%DUELS%" --own duel-ceiling-bids\games.sbg --dir train-bonecrusher --guard "duel-v6-v6bc,havi-reads-bc" --workers %WORKERS%
set GATE=%ERRORLEVEL%
if "%GATE%"=="0" goto passed
echo.
if "%GATE%"=="3" (echo THE GATE WAS NOT PASSED. The long tests were skipped. See train-bonecrusher\REPORT.md) else (echo Training stopped on an error, shown above. The long tests were not started.)
pause
exit /b 1

:passed
echo.
echo ===== Job 2 of 3: version 6 against version 6 with the new model, 10,000 games =====
node ..\arena\version_duel.mjs --a versions\v6\sbcli.exe --b versions\v6\sbcli.exe --a-name v6 --b-name v6-bc --models ..\models\round2-read --b-models ..\models\round2-read-bc --bot N+ --games 10000 --dets 64 --nodes 20000 --pair-seeds --workers %WORKERS% --dir duel-v6-v6bc
node ..\arena\duel_divergences.mjs duel-v6-v6bc

echo.
echo ===== Job 3 of 3: version 6 with the new model against HaviEngine, 10,000 games =====
node ..\arena\havi_series.mjs --sbcli versions\v6\sbcli.exe --models ..\models\round2-read-bc --games 10000 --dets 64 --nodes 20000 --havi 5d092f9 --havi-ms 1000 --workers %WORKERS% --dir havi-reads-bc --bot N+

echo.
echo Stopped or finished. Results: train-bonecrusher\REPORT.md, duel-v6-v6bc\REPORT.md and DIVERGENCES.md, havi-reads-bc\REPORT.md
pause
