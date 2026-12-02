@echo off
rem build.cmd -- builds Tapped Out.exe and Tapped Out Settings.exe into the tstorecomp folder (2026-12-01), with the
rem C# compiler built into Windows (.NET Framework 4.x), so nothing needs installing. The icon is tsto.ico (made from
rem the APK by tools\make_icon.py; game art, so the exes are not in git either).
setlocal
set CSC=%WINDIR%\Microsoft.NET\Framework64\v4.0.30319\csc.exe
set HERE=%~dp0
set ROOT=%HERE%..
if not exist "%ROOT%\tsto.ico" python -I "%ROOT%\tools\make_icon.py" || exit /b 1
set COMMON=/nologo /target:winexe /optimize+ /win32icon:"%ROOT%\tsto.ico" /r:System.Windows.Forms.dll /r:System.Drawing.dll
"%CSC%" %COMMON% /out:"%ROOT%\Tapped Out.exe" "%HERE%Play.cs" "%HERE%Common.cs" || exit /b 1
"%CSC%" %COMMON% /out:"%ROOT%\Tapped Out Settings.exe" "%HERE%Settings.cs" "%HERE%Common.cs" || exit /b 1
echo built: "%ROOT%\Tapped Out.exe" and "%ROOT%\Tapped Out Settings.exe"
