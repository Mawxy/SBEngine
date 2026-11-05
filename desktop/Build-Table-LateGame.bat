@echo off
rem Adds late-game hands to the v2 equity table: 150,000 full hands from exactly the jockey states with a pool of 8 or less.
rem Put this and sbtable.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: table3\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity table: late-game hands (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
if not exist table2\round2\hands.csv (echo table2 not found. Run Build-Table.bat first. & pause & exit /b 1)
sbtable.exe --hands 0 --bids 0 --exact 150000 --rounds 1 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table2\met.txt --base table2\round2\hands.csv --dir table3
echo.
echo Stopped or finished. Results: table3\REPORT.md
pause
