@echo off
rem The same as Run-OBDP-Server.bat, but the bots are Flightline version 5 (versions\v5\sbcli.exe)
rem instead of the 2026-11-10 program in this folder. The server script is the current one
rem (move API v1.2). Run only one of the two launchers at a time: they use the same port.
rem Flightline N-, N and N+ as OBDP v1.2 bots (BotArena): GET /api/health and POST /api/move on local port 8080,
rem published to the internet with Tailscale Funnel (a second window).
rem Needs Node.js, Tailscale with Funnel turned on for your tailnet, and next to this file:
rem sbcli.exe and training2\promoted, and ..\arena\obdp_server.mjs (the arena folder beside this one).
rem Every request and reply is logged to obdp-log.jsonl.
rem To stop: close this window and the "Tailscale Funnel" window.
cd /d "%~dp0"
title Flightline OBDP endpoint (version 5)
where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v5\sbcli.exe (echo versions\v5\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\arena\obdp_server.mjs (echo ..\arena\obdp_server.mjs is missing: it lives in the arena folder beside this one. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
set PORT=8080
rem One server, three bots, a path each on the same address:
rem   https://<your address>/nminus/api/move   Flightline N-  (no trained networks)
rem   https://<your address>/n/api/move        Flightline N   (trained networks, by chips)
rem   https://<your address>/nplus/api/move    Flightline N+  (trained networks, by game equity)
rem Health is the same with /api/health. BOT is the one that also answers the bare /api/move.
set BOT=N
set TS=tailscale
where tailscale >nul 2>nul || set TS="%ProgramFiles%\Tailscale\tailscale.exe"
start "Tailscale Funnel" cmd /k %TS% funnel %PORT%
echo The Tailscale Funnel window shows the public address (https://...ts.net). The first time,
echo it may print a link to turn Funnel on for your tailnet: open it, approve, then run this again.
echo.
if "%MODELS%"=="" (node ..\arena\obdp_server.mjs --sbcli versions\v5\sbcli.exe --port %PORT% --bot %BOT%) else (node ..\arena\obdp_server.mjs --sbcli versions\v5\sbcli.exe --models %MODELS% --port %PORT% --bot %BOT%)
pause
