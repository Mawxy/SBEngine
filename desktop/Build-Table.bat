@echo off
rem Equity table v4 (fixed bidding): hands at every score, bidding-only deals, and 150,000 hands from exact late-game jockey states. Starts from table2\met.txt.
rem Put this and sbtable.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: table4\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity table build v4 (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
set START=
if exist table2\met.txt set START=--met table2\met.txt
sbtable.exe --hands 60000 --bids 40000 --exact 150000 --rounds 1 --dets 64 --nodes 20000 --bidding learned --models %MODELS% %START% --dir table4
echo.
echo Stopped or finished. Results: table4\REPORT.md
pause
