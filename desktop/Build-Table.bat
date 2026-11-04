@echo off
rem Match equity table v2: bidding from the exact score, play from nearby scores, equity engine, 2 rounds. Starts from table\met.txt if it exists.
rem Put this and sbtable.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: table2\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity table build v2 (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
set START=
if exist table\met.txt set START=--met table\met.txt
sbtable.exe --hands 60000 --bids 40000 --rounds 2 --dets 64 --nodes 20000 --bidding learned --models %MODELS% %START% --dir table2
echo.
echo Stopped or finished. Results: table2\REPORT.md
pause
