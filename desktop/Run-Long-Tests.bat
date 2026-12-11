@echo off
rem Long tests, run in order. Close the window or press Ctrl+C to pause; double-click again to resume where it stopped.
rem Part 1: is winning the lead early worth it? The tested side adds 0-6 chips to its value of leading,
rem         only while both pools are 20+. Results: test-early-lead\REPORT.md
rem Part 2: the same bonus at every score, to tell "bid more early" from "bid more always". Results: test-lead-always\REPORT.md
rem Part 3: what is being jockey worth, in games won and in chips, at scores 30 down to 3. Results: test-jockey-worth\REPORT.md
rem All parts use the trained models and learned bidding, as the app plays.
cd /d "%~dp0"
title Spectacular Bid long tests
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
echo Part 1 of 3: lead bonus early in the game only (both pools 20 or more)
sbsweep.exe --param lead_bonus --values 0,1,2,3,4,6 --baseline 0 --set lead_bonus_min_pool=20 --pairs 2000 --dets 32 --nodes 20000 --bidding learned --models %MODELS% --dir test-early-lead
echo.
echo Part 2 of 3: lead bonus at every score
sbsweep.exe --param lead_bonus --values 0,2,4 --baseline 0 --set lead_bonus_min_pool=0 --pairs 2000 --dets 32 --nodes 20000 --bidding learned --models %MODELS% --dir test-lead-always
echo.
echo Part 3 of 3: what being jockey is worth
sbworth.exe --scores 30,20,15,10,5,3 --chips 3 --pairs 2000 --dets 32 --nodes 20000 --bidding learned --models %MODELS% --dir test-jockey-worth
echo.
echo All done. Results: test-early-lead, test-lead-always and test-jockey-worth (REPORT.md in each).
pause
