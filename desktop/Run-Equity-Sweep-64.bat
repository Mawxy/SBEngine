@echo off
rem Equity engine vs chip engine at 64 x 20000: full games scored by wins, plus the equity table check, with the newest equity table.
rem Put this and sbsweep.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: sweep-equity-64-%TNAME%\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity vs chips sweep (64 x 20000)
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
sbsweep.exe --param equity --values 1 --baseline 0 --pairs 10000 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met %TNAME%\met.txt --dir sweep-equity-64-%TNAME%
echo.
echo Stopped or finished. Results: sweep-equity-64-%TNAME%\REPORT.md
pause
