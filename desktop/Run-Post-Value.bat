@echo off
rem What holding the post is worth (and how far off the bidding estimate is): 48,000 deals, each played twice (once with each player holding the post).
rem Twelve scores, 4,000 deals each: 30-30, 20-20, 10-10, 5-5, 3-3, 2-2 (the calibration's own scores, plus 20-20) and six unequal ones
rem (17-23, 10-20, 10-30, 5-10, 5-20, 3-10) to see whether the smaller pool alone decides the correction.
rem Deals go round the scores in turn, so stopping early leaves every score with the same number. About 7 to 9 hours on Weaver.
rem Do not run a BotArena duel at the same time: both want every core.
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-post-%TNAME%\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid post value (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
rem Newest equity table.
set TNAME=
if exist table2\met.txt set TNAME=table2
if exist table4\met.txt set TNAME=table4
if exist table5\met.txt set TNAME=table5
if exist table6\met.txt set TNAME=table6
if exist table7\met.txt set TNAME=table7
if exist table8\met.txt set TNAME=table8
if exist table9\met.txt set TNAME=table9
if "%TNAME%"=="" (echo No equity table found. Run Build-Table.bat first. & pause & exit /b 1)
echo Using %TNAME%\met.txt
sbcheck.exe post --deals 48000 --pools 30-30,20-20,10-10,5-5,3-3,2-2,17-23,10-20,10-30,5-10,5-20,3-10 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met %TNAME%\met.txt --dir check-post-%TNAME%
echo.
echo Stopped or finished. Results: check-post-%TNAME%\REPORT.md
pause
