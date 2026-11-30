@echo off
setlocal
set "REPO_ROOT=%~dp0"
if "%REPO_ROOT:~-1%"=="\" set "REPO_ROOT=%REPO_ROOT:~0,-1%"
set "BIN_DIR=%REPO_ROOT%\build\bin"
set "EXE=%BIN_DIR%\et_cap_qt.exe"
if defined ETCAP_QT_ENV (set "QT_ENV=%ETCAP_QT_ENV%") else if exist "D:\xdclab-env\env\Library\bin\Qt6Core.dll" (set "QT_ENV=D:\xdclab-env\env") else if defined CONDA_PREFIX (set "QT_ENV=%CONDA_PREFIX%") else (set "QT_ENV=D:\xdclab-env\env")
set "PATH=%BIN_DIR%;%QT_ENV%\Library\bin;%QT_ENV%\Library\lib\qt6\bin;%PATH%"
set "QT_PLUGIN_PATH=%QT_ENV%\Library\lib\qt6\plugins"
set "QML2_IMPORT_PATH=%QT_ENV%\Library\lib\qt6\qml"
start "" /D "%BIN_DIR%" "%EXE%" --kit lite --lite-120fps %*
endlocal
