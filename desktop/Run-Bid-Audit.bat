@echo off
rem Bid audit: does the engine ever make a bid that another bid clearly beats?
rem RUN THIS BEFORE ANY TABLE BUILD OR SWEEP, with the sbcheck.exe and models that will do the run.
rem It deals hands at late-game scores (every pair of pools from 1,2,3,4,5,6,8,10,12, and each of those
rem against 20 and 30, either side as jockey), lets the engine bid at full strength, and at every bidding
rem decision also plays out the nearest other actions (accept, raise, open lower or higher, pass) to the
rem end of the game. About half an hour. It always starts from nothing.
rem The last line says PASS or FAIL. Details: check-bids-%TNAME%\REPORT.md
cd /d "%~dp0"
title Spectacular Bid bid audit (64 x 20000)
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
if exist table8\met.txt set TNAME=table8
if exist table9\met.txt set TNAME=table9
if "%TNAME%"=="" (echo No equity table found. & pause & exit /b 1)
echo Using %TNAME%\met.txt
sbcheck.exe bids --deals 30 --engine equity --dets 64 --nodes 20000 --models %MODELS% --met %TNAME%\met.txt --dir check-bids-%TNAME%
echo.
echo PASS or FAIL is on the line above. Details: check-bids-%TNAME%\REPORT.md
pause
