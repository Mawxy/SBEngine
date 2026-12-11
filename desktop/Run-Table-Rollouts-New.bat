@echo off
rem Checks the newest equity table with full-game rollouts from 24 scores (list below).
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-rollout-%TNAME%\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity table rollouts (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
rem Newest equity table: table6 (real hands at every score), else table5, table4, table2.
set TNAME=
if exist table2\met.txt set TNAME=table2
if exist table4\met.txt set TNAME=table4
if exist table5\met.txt set TNAME=table5
if exist table6\met.txt set TNAME=table6
if exist table7\met.txt set TNAME=table7
if exist table8\met.txt set TNAME=table8
if exist table9\met.txt set TNAME=table9
if "%TNAME%"=="" (echo No equity table found. Run Build-Table.bat first. & pause & exit /b 1)
rem States tested: my pool - opponent's pool - jockey (me, or n for nobody), 1000 games each.
rem 30-30-n is the one control: equal scores with nobody as jockey must come out 50/50, so it tests
rem the rollout itself. The other equal-score "nobody" states (20-20, 10-10, 5-5, 3-3) were dropped
rem on 2026-11-10: also 50/50 by symmetry, about a fifth of the run, and they told us nothing about the table.
rem In their place: jockey states the old list did not cover (25-25, 15-15, 8-8, and 10-5 with me jockey).
rem Results are kept per state, so a folder from the old list just gets the new states added.
rem 2026-11-13: low scores added for table7 (the table6 rollouts went no lower than 3-3):
rem 1-3, 3-1, 2-2, 2-4, 4-2 with me jockey, and 1-4 with me jockey and with nobody (the table says the
rem jockey on 1 chip against 4 does worse than with nobody as jockey: 8.5 against 15.2).
set STATES=30-30-me,30-30-n,25-25-me,20-20-me,15-15-me,10-10-me,8-8-me,5-5-me,3-3-me,25-15-n,20-10-n,15-5-n,10-5-n,15-10-me,10-15-me,10-5-me,5-10-me,1-3-me,3-1-me,2-2-me,2-4-me,4-2-me,1-4-me,1-4-n
echo Using %TNAME%\met.txt
sbcheck.exe rollout --games 1000 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met %TNAME%\met.txt --states %STATES% --dir check-rollout-%TNAME%
echo.
echo Stopped or finished. Results: check-rollout-%TNAME%\REPORT.md
pause
