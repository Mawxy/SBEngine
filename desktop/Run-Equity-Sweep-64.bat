@echo off
rem Equity engine vs chip engine at 64 x 20000: full games scored by wins, plus the equity table check.
rem Put this and sbsweep.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: sweep-equity-64\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity vs chips sweep (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
sbsweep.exe --param equity --values 1 --baseline 0 --pairs 10000 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --dir sweep-equity-64
echo.
echo Stopped or finished. Results: sweep-equity-64\REPORT.md
pause
