@echo off
setlocal
set "REPO_ROOT=%~dp0"
if "%REPO_ROOT:~-1%"=="\" set "REPO_ROOT=%REPO_ROOT:~0,-1%"
echo ============================================================
echo   Building et-cap-pro-dual (Release, Qt 6.11.1 + DirectML)
echo ============================================================
powershell -NoProfile -ExecutionPolicy Bypass -File "%REPO_ROOT%\scripts\build_windows.ps1" -Configuration Release
set "EXIT_CODE=%ERRORLEVEL%"
echo.
if "%EXIT_CODE%"=="0" (
  echo [OK] Build succeeded: %REPO_ROOT%\build\bin\et_cap_qt.exe
) else (
  echo [FAILED] Build failed with exit code %EXIT_CODE%
)
if /I not "%~1"=="--no-pause" pause
exit /b %EXIT_CODE%
