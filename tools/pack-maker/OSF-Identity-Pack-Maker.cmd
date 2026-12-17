@echo off
setlocal
set "SCRIPT_DIR=%~dp0"
set "PS_SCRIPT=%SCRIPT_DIR%osf-pack-maker.ps1"
set "HTML_FILE=%SCRIPT_DIR%OSF-Identity-Pack-Maker.html"

rem Use Windows PowerShell 5.1 even when PowerShell 7 is installed: pwsh 7.6 crashes under MO2's USVFS.
set "PS_EXE=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
rem Drop any module path inherited from a PowerShell 7 session so 5.1 loads its own modules.
set "PSModulePath="

if "%~1"=="" (
    "%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" -AutoLaunch
    exit /b %ERRORLEVEL%
)

rem Drag-and-drop smart routing when a file path (not starting with '-') is passed:
set "FIRST=%~1"
if "%FIRST:~0,1%"=="-" goto :passthrough
if not exist "%~1" goto :passthrough
set "EXT=%~x1"
if /I "%EXT%"==".log" goto :drop_log
if /I "%EXT%"==".7z" goto :drop_arc
if /I "%EXT%"==".rar" goto :drop_arc
if /I "%EXT%"==".zip" goto :drop_zip
if /I "%EXT%"==".json" goto :drop_preset
if /I "%EXT%"==".npc" goto :drop_preset
goto :passthrough

:drop_log
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" -CheckLog -LogPath "%~1"
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%

:drop_arc
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" -ExtractArchive "%~1"
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%

:drop_zip
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" -InstallZip "%~1"
set "RC=%ERRORLEVEL%"
echo.
pause
exit /b %RC%

:drop_preset
echo Opening OSF Identity Pack Maker - drop "%~nx1" into the browser window to build a pack.
if exist "%HTML_FILE%" (
    start "" "%HTML_FILE%"
    exit /b 0
)
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" -Open
exit /b %ERRORLEVEL%

:passthrough
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -File "%PS_SCRIPT%" %*
exit /b %ERRORLEVEL%
