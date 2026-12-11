@echo off
rem Equity table v7: rebuilt after the bid fix of 2026-11-10. Every hand with bidding in it is played again
rem by the fixed engine; nothing bid by the old engine is kept.
rem Opening bid (Max, 2026-11-11): the opener always starts at 1 and raises by 1 (no parity opening).
rem
rem Pools only go down, so the low end is built first and the rest is played on top of it:
rem   Step 1  scores where either side has 8 chips or fewer, up to 80 hands each, played with table6.
rem           Only a stepping stone: table6 is wrong at 1 and 2 chips, and these hands replace those rows.
rem   Step 2  the same scores again, up to 300 hands each, played with step 1's table. These are the hands kept.
rem   Step 3  every score with a jockey where both sides have 9 or more, up to 150 hands each, played with step 2's table.
rem A score that is nearly decided gets fewer hands (down to half): it needs fewer for the same accuracy.
rem Kept from table5 and table6: only hands with no jockey (no bidding) where both sides have 9 or more.
rem
rem About 200,000 hands (30,000 + 111,000 + 59,000), 16 to 20 hours. Close the window or press Ctrl+C to pause; double-click again to resume.
rem It will not start until Run-Bid-Audit.bat has finished with PASS on this sbcheck.exe (check-bids-table6\REPORT.md).
rem (The long audit of the parity opening, check-bids-long-table6, failed on one score; that opening is gone.)
rem Results: table7\REPORT.md (read the chip check and the jockey check). Working files: table7-work\
cd /d "%~dp0"
title Spectacular Bid equity table build v7 (64 x 20000)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted next to this file. & pause & exit /b 1)
if not exist table6\round1\hands.csv (echo table6 not found. & pause & exit /b 1)
if not exist table5\round1\hands.csv (echo table5 not found. & pause & exit /b 1)
if not exist table6\met.txt (echo table6\met.txt not found. & pause & exit /b 1)
findstr /l /c:"PASS**: " check-bids-table6\REPORT.md >nul 2>&1
if errorlevel 1 (echo The bid audit has not finished with PASS. Run Run-Bid-Audit.bat first, then see check-bids-table6\REPORT.md. Nothing was started. & pause & exit /b 1)
if not exist table7-work mkdir table7-work
set OLD=table6\round1\hands.csv,table5\round1\hands.csv
if not exist table7-work\old-high.csv sbtable.exe --filter %OLD% --out table7-work\old-high.csv --min-pool 9
if not exist table7-work\old-high.csv (echo Could not write table7-work\old-high.csv. & pause & exit /b 1)
if not exist table7-work\old-high-nobody.csv sbtable.exe --filter %OLD% --out table7-work\old-high-nobody.csv --min-pool 9 --nobody 1
if not exist table7-work\old-high-nobody.csv (echo Could not write table7-work\old-high-nobody.csv. & pause & exit /b 1)
set COMMON=--hands 0 --bids 0 --exact-fill 1 --exact-scale 1 --rounds 1 --dets 64 --nodes 20000 --bidding learned --models %MODELS%
echo.
echo Step 1 of 3: the low end, up to 80 hands a score, played with table6
if not exist table7-work\low1\met.txt sbtable.exe %COMMON% --exact-min 80 --exact-max-pool 8 --met table6\met.txt --base table7-work\old-high.csv --dir table7-work\low1
if not exist table7-work\low1\met.txt goto stopped
echo.
echo Step 2 of 3: the low end again, up to 300 hands a score, played with step 1's table
if not exist table7-work\low2\met.txt sbtable.exe %COMMON% --exact-min 300 --exact-max-pool 8 --met table7-work\low1\met.txt --base table7-work\old-high.csv --dir table7-work\low2
if not exist table7-work\low2\met.txt goto stopped
echo.
echo Step 3 of 3: every other score with a jockey, up to 150 hands a score, played with step 2's table
if not exist table7\met.txt sbtable.exe %COMMON% --exact-min 150 --met table7-work\low2\met.txt --base table7-work\old-high-nobody.csv,table7-work\low2\round1\hands.csv --dir table7
if not exist table7\met.txt goto stopped
echo.
echo Finished. Results: table7\REPORT.md
echo Next: Run-Bid-Audit.bat, which will pick table7 up by itself.
pause
exit /b 0
:stopped
echo.
echo Stopped before the end. Double-click again to resume.
pause
