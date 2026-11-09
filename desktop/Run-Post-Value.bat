@echo off
rem What holding the post is worth (and how far off the bidding estimate is) at 30-30, 10-10, 5-5, 3-3 and 2-2: 50,000 deals, each played twice (once with each player holding the post).
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-post-%TNAME%\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid post value (64 x 20000)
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
if "%TNAME%"=="" (echo No equity table found. Run Build-Table.bat first. & pause & exit /b 1)
echo Using %TNAME%\met.txt
sbcheck.exe post --deals 50000 --pools 30-30,10-10,5-5,3-3,2-2 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met %TNAME%\met.txt --dir check-post-%TNAME%
echo.
echo Stopped or finished. Results: check-post-%TNAME%\REPORT.md
pause
