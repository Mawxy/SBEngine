@echo off
rem Equity engine vs chip engine: full self-play games scored by wins, trained models.
rem Put this and sbsweep.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: sweep-equity\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity vs chips sweep
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
sbsweep.exe --param equity --values 1 --baseline 0 --pairs 2000 --dets 32 --nodes 20000 --bidding learned --models %MODELS% --dir sweep-equity
echo.
echo Sweep stopped or finished. Results: sweep-equity\REPORT.md
pause
