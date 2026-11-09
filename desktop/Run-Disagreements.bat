@echo off
rem Where the chip and equity engines choose differently, and which choice wins more (rollouts to the end of the hand), with the newest equity table.
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-disagree-%TNAME%\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity vs chips disagreements (64 x 20000)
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
sbcheck.exe disagree --games 1000 --rollouts 8 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met %TNAME%\met.txt --dir check-disagree-%TNAME%
echo.
echo Stopped or finished. Results: check-disagree-%TNAME%\REPORT.md
pause
