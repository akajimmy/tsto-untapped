@echo off
rem play-native.cmd -- kept so existing shortcuts still work (2026-12-01): it now plays the CURRENT server profile,
rem exactly like play.cmd. Choose the server with launcher.cmd; profiles live in profiles\ (local = the offline
rem local server, as this script always played before). Everything it used to set is now in play.ps1. The old
rem script is in git (tstorecomp history).
call "%~dp0play.cmd" %*
