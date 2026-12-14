@echo off
rem play.cmd [PROFILE] [-DryRun] -- play Tapped Out natively against the current server profile (2026-12-01).
rem The current profile is chosen with launcher.cmd (or set in profiles\current.txt); give a profile name to play
rem another one just this once. Everything else is in play.ps1.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0..\play.ps1" %*
