@echo off
rem Where the chip and equity engines choose differently, and which choice wins more (rollouts to the end of the hand).
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-disagree-v2\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid equity vs chips disagreements (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
if not exist table2\met.txt (echo table2\met.txt not found. Run Build-Table.bat first. & pause & exit /b 1)
sbcheck.exe disagree --games 1000 --rollouts 8 --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table2\met.txt --dir check-disagree-v2
echo.
echo Stopped or finished. Results: check-disagree-v2\REPORT.md
pause
