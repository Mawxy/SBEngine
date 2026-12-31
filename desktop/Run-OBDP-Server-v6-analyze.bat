@echo off
rem The BotArena server with Flightline version 6 (versions\v6-analyze\sbcli.exe): version 5 that reads the
rem opponent's plays. This program is version 6 that also reports what POST /api/analyze needs (its moves
rem and bids are the same); it replaces Run-OBDP-Server-v6.bat. Three things differ from Run-OBDP-Server-v5.bat:
rem   - the models folder is ..\models\round2-read, which holds the choice model (read.bin). Without it
rem     version 6 plays as version 5, and the server prints a WARNING line when it starts.
rem   - DETS: every decision searches 64 deals (the server's own default is 32).
rem   - ENGINES: two engine programs per bot, so two games at once do not wait on each other.
rem If the arena reports timeouts, lower DETS (48, then 32) before anything else.
rem Run only one of the server launchers at a time: they use the same port.
rem Flightline N-, N and N+ as OBDP v1.2 bots (BotArena): GET /api/health, POST /api/move and POST /api/analyze on local port 8080,
rem published to the internet with Tailscale Funnel (a second window).
rem Needs Node.js, Tailscale with Funnel turned on for your tailnet, and next to this file:
rem versions\v6-analyze\sbcli.exe, ..\models\round2-read and ..\arena\obdp_server.mjs (the arena folder beside this one).
rem Every request and reply is logged to obdp-log.jsonl.
rem To stop: close this window and the "Tailscale Funnel" window.
cd /d "%~dp0"
title Flightline OBDP endpoint (version 6)
where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist versions\v6-analyze\sbcli.exe (echo versions\v6-analyze\sbcli.exe is missing. & pause & exit /b 1)
if not exist ..\models\round2-read\read.bin (echo ..\models\round2-read\read.bin is missing: without it version 6 plays as version 5. & pause & exit /b 1)
if not exist ..\arena\obdp_server.mjs (echo ..\arena\obdp_server.mjs is missing: it lives in the arena folder beside this one. & pause & exit /b 1)
set MODELS=..\models\round2-read
set PORT=8080
set DETS=64
set ENGINES=2
rem One server, three bots, a path each on the same address:
rem   https://<your address>/nminus/api/move   Flightline N-  (no trained networks)
rem   https://<your address>/n/api/move        Flightline N   (trained networks, by chips)
rem   https://<your address>/nplus/api/move    Flightline N+  (trained networks, by game equity)
rem Health is the same with /api/health, and the ranked list of options with /api/analyze. BOT is the one that also answers the bare /api/move.
set BOT=N
set TS=tailscale
where tailscale >nul 2>nul || set TS="%ProgramFiles%\Tailscale\tailscale.exe"
start "Tailscale Funnel" cmd /k %TS% funnel %PORT%
echo The Tailscale Funnel window shows the public address (https://...ts.net). The first time,
echo it may print a link to turn Funnel on for your tailnet: open it, approve, then run this again.
echo.
node ..\arena\obdp_server.mjs --sbcli versions\v6-analyze\sbcli.exe --models %MODELS% --port %PORT% --bot %BOT% --dets %DETS% --engines %ENGINES%
pause
