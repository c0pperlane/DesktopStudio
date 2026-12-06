@echo off
rem Spike build: Qt from aqtinstall in %TEMP%\qt-desktopstudio, MSVC 2022 Build Tools, Ninja from pip.
setlocal
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
set "QTDIR=%TEMP%\qt-desktopstudio\6.10.3\msvc2022_64"
set "PATH=C:\Program Files\CMake\bin;%APPDATA%\Python\Python312\Scripts;%PATH%"
set "BUILD=%TEMP%\qmlhost-spike-build"
cmake -S "%~dp0." -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="%QTDIR%" || exit /b 1
cmake --build "%BUILD%" || exit /b 1
echo built %BUILD%\QmlHostSpike.exe
