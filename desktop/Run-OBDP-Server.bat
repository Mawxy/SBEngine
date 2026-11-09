@echo off
rem SB Engine as an OBDP v1.2 bot (BotArena): GET /api/health and POST /api/move on local port 8080,
rem published to the internet with Tailscale Funnel (a second window).
rem Needs Node.js, Tailscale with Funnel turned on for your tailnet, and next to this file:
rem sbcli.exe, arena\obdp_server.mjs, training2\promoted.
rem Every request and reply is logged to obdp-log.jsonl.
rem To stop: close this window and the "Tailscale Funnel" window.
cd /d "%~dp0"
title SB Engine OBDP endpoint
where node >nul 2>nul || (echo Node.js is not installed. Get the LTS version from nodejs.org, then run this again. & pause & exit /b 1)
if not exist sbcli.exe (echo sbcli.exe is missing from this folder. & pause & exit /b 1)
if not exist arena\obdp_server.mjs (echo arena\obdp_server.mjs is missing from this folder. & pause & exit /b 1)
set MODELS=
if exist training\promoted\info.bin set MODELS=training\promoted
if exist training2\promoted\info.bin set MODELS=training2\promoted
set PORT=8080
set TS=tailscale
where tailscale >nul 2>nul || set TS="%ProgramFiles%\Tailscale\tailscale.exe"
start "Tailscale Funnel" cmd /k %TS% funnel %PORT%
echo The Tailscale Funnel window shows the public address (https://...ts.net). The first time,
echo it may print a link to turn Funnel on for your tailnet: open it, approve, then run this again.
echo.
if "%MODELS%"=="" (node arena\obdp_server.mjs --sbcli sbcli.exe --port %PORT%) else (node arena\obdp_server.mjs --sbcli sbcli.exe --models %MODELS% --port %PORT%)
pause
