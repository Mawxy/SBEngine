@echo off
rem One Flightline version against another: full games, the same deals with seats swapped, scored by games won.
rem This copy plays version 4 (today's engine) against version 1 (the original NNUE + table engine): it asks whether
rem everything changed since has made the bot win more: the post correction, draws as random, solve first and table9.
rem Run-Version-Duel.bat is the same launcher for v2 against v3. A is the older version.
rem Needs Node.js. Results in the folder named by DIR: REPORT.md (updated every 10 games, with the time left),
rem games.csv (one line per game), hands.csv (one line per hand) and games.sbg (every game's full record).
rem Close the window or press Ctrl+C to pause; double-click again to resume.
cd /d "%~dp0"

rem ---- the two versions (folders holding sbcli.exe) ----
set A_NAME=v1
set A_EXE=versions\v1\sbcli.exe
set B_NAME=v4
set B_EXE=versions\v4\sbcli.exe

rem ---- settings ----
rem Both sides play as the same bot: N+ (trained networks, by game equity), N (by chips) or N- (no networks).
set BOT=N+
set GAMES=10000
set DETS=64
set NODES=20000
set DIR=duel-%A_NAME%-%B_NAME%
set /a WORKERS=%NUMBER_OF_PROCESSORS%-1

title Flightline %B_NAME% against %A_NAME%, %GAMES% games (%DETS% x %NODES%)
where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist %A_EXE% (echo %A_EXE% is missing. & pause & exit /b 1)
if not exist %B_EXE% (echo %B_EXE% is missing. & pause & exit /b 1)
if not exist ..\arena\version_duel.mjs (echo ..\arena\version_duel.mjs is missing: it lives in the arena folder beside this one. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
if "%MODELS%"=="" (echo No trained models found in training\promoted or training2\promoted. & pause & exit /b 1)

echo Flightline %B_NAME% against %A_NAME%, both as %BOT%, models %MODELS%, %WORKERS% games at a time.
node ..\arena\version_duel.mjs --a %A_EXE% --b %B_EXE% --a-name %A_NAME% --b-name %B_NAME% --models %MODELS% --bot %BOT% --games %GAMES% --dets %DETS% --nodes %NODES% --workers %WORKERS% --dir %DIR%
echo.
echo Stopped or finished. Results: %DIR%\REPORT.md
pause
