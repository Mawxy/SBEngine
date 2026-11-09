@echo off
rem Equity table v6: real hands from every score (at least 150 each, 200,000 in all) blended with the estimate borrowed from nearby scores. Reuses table5's hands and starts from table5\met.txt.
rem Put this and sbtable.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: table6\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
rem Install the fixed build if it is waiting (it could not replace sbtable.exe while the old build was running).
if exist sbtable-new.exe move /y sbtable-new.exe sbtable.exe >nul
title Spectacular Bid equity table build v6 (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
if not exist table5\round1\hands.csv (echo table5 not found. & pause & exit /b 1)
sbtable.exe --hands 0 --bids 0 --exact 200000 --exact-min 150 --rounds 1 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table5\met.txt --base table5\round1\hands.csv --dir table6
echo.
echo Stopped or finished. Results: table6\REPORT.md
pause
