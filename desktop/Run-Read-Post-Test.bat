@echo off
rem Is the post by the score worth anything once the engine reads plays?
rem The same program on both sides, both reading the opponent's plays (SB_READ=1). One side bids with
rem version 5's correction (SB_POST=knots), the other with the post table. Nothing else differs, so
rem with pair seeds the two games of a pair stay move for move alike until a bid differs.
rem 20,000 full games, 64 deals x 20000 nodes, about 10 hours. The range is about plus or minus 0.45
rem at 10,000 games and 0.32 at 20,000; the report is good to read at any point after 10,000.
rem Results in duel-read-post: REPORT.md, and DIVERGENCES.md at the end (where the bids first differed
rem and how those pairs came out).
rem
rem If tonight's run (Run-Tonight-12-16.bat) is still going, this waits for its last job to finish.
rem Saves as it goes. Close the window to pause; double-click again to carry on.
cd /d "%~dp0"
title Reading on both sides: version 5's bids against the post table, 20,000 games

where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
for %%F in (versions\read-test\sbcli.exe ..\arena\version_duel.mjs ..\arena\duel_divergences.mjs ..\models\round2-read\read.bin) do if not exist %%F (echo %%F is missing. & pause & exit /b 1)
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

:wait
if not exist duel-tricky\REPORT.md goto notyet
findstr /c:"10000 of 10000" duel-tricky\REPORT.md >nul && goto go
:notyet
echo %time%  Tonight's run is still going (its last job, duel-tricky, is not finished). Checking again in a minute.
timeout /t 60 /nobreak >nul
goto wait
:go
timeout /t 60 /nobreak >nul

node ..\arena\version_duel.mjs --a versions\read-test\sbcli.exe --b versions\read-test\sbcli.exe --a-name reads --b-name reads-post --models ..\models\round2-read --bot N+ --games 20000 --dets 64 --nodes 20000 --pair-seeds "--a-env" "SB_READ=1,SB_POST=knots" "--b-env" "SB_READ=1" --workers %WORKERS% --dir duel-read-post
node ..\arena\duel_divergences.mjs duel-read-post

echo.
echo Stopped or finished. Results: duel-read-post\REPORT.md and DIVERGENCES.md
pause
