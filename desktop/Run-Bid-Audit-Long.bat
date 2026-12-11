@echo off
rem Long bid audit: the same test as Run-Bid-Audit.bat with about 19 times the deals and a fuller grid.
rem Scores: every pair of pools from 1 to 12 and 15, and each of those against 20, either side as jockey
rem (195 scores), 340 deals each. About 12 to 14 hours.
rem It can be stopped at any time (close the window): only the deals in progress are lost, and running
rem this file again carries on where it stopped. REPORT.md is rewritten every 50 deals, so it can be
rem read while the run is going. The scores are done in turn, so a part-finished run covers all of them.
rem IF sbcheck.exe OR THE MODELS OR THE TABLE CHANGE, rename or remove the folder first: a result must
rem belong to the build that made it.
rem Details: check-bids-long-%TNAME%\REPORT.md (PASS or FAIL at the top, then the tables by chip count).
cd /d "%~dp0"
title Spectacular Bid long bid audit (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
rem Newest equity table.
set TNAME=
if exist table2\met.txt set TNAME=table2
if exist table4\met.txt set TNAME=table4
if exist table5\met.txt set TNAME=table5
if exist table6\met.txt set TNAME=table6
if exist table7\met.txt set TNAME=table7
if "%TNAME%"=="" (echo No equity table found. & pause & exit /b 1)
echo Using %TNAME%\met.txt
sbcheck.exe bids --deals 340 --pools 1,2,3,4,5,6,7,8,9,10,11,12,15 --big 20 --seed 3 --resume 1 --engine equity --dets 64 --nodes 20000 --models %MODELS% --met %TNAME%\met.txt --dir check-bids-long-%TNAME%
echo.
echo PASS or FAIL is on the line above. Details: check-bids-long-%TNAME%\REPORT.md
pause
