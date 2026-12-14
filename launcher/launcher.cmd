@echo off
rem launcher.cmd -- the small window for choosing which server Tapped Out plays on (2026-12-01). Open it only to
rem switch; play.cmd plays the chosen server every time without asking.
start "" powershell -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File "%~dp0launcher.ps1" %*
