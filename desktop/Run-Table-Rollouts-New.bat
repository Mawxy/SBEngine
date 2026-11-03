@echo off
rem Checks the new equity table (table\met.txt from Build-Table.bat) with the same rollouts as Run-Table-Rollouts.bat.
rem Put this and sbcheck.exe next to SpectacularBid.exe (the folder with training2\promoted or training\promoted).
rem Results: check-rollout-new\REPORT.md. Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"
title Spectacular Bid new equity table rollouts (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
if not exist table\met.txt (echo table\met.txt not found. Run Build-Table.bat first. & pause & exit /b 1)
sbcheck.exe rollout --games 1000 --engine equity --dets 64 --nodes 20000 --bidding learned --models %MODELS% --met table\met.txt --dir check-rollout-new
echo.
echo Stopped or finished. Results: check-rollout-new\REPORT.md
pause
