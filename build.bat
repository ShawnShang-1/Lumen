@echo off
setlocal
set ROOT=%~dp0
set GCC=%ROOT%tools\w64devkit\bin
if not exist "%GCC%\g++.exe" (
  echo g++ not found at %GCC%
  exit /b 1
)
set PATH=%GCC%;%PATH%
if not exist "%ROOT%dist" mkdir "%ROOT%dist"
pushd "%ROOT%"
windres -O coff -i app.rc -o app.res
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -s -static-libgcc -static-libstdc++ -fno-exceptions -fno-rtti -finput-charset=UTF-8 -fexec-charset=UTF-8 -mwindows -o dist\Lumen.exe src\main.cpp src\sensors.cpp src\embed.cpp src\procs.cpp src\paint.cpp src\details.cpp src\fps.cpp src\shot.cpp src\selftest.cpp app.res -luser32 -lgdi32 -lpdh -lpsapi -lshell32 -lole32 -ldxgi -ladvapi32 -lmsimg32 -ldwmapi
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -s -static-libgcc -static-libstdc++ -fno-exceptions -fno-rtti -finput-charset=UTF-8 -fexec-charset=UTF-8 -mwindows -o dist\LumenTestGame.exe src\testgame.cpp -ld3d11 -ldxgi -lgdi32 -luser32 -lole32
if errorlevel 1 exit /b 1
popd
echo built dist\Lumen.exe and dist\LumenTestGame.exe
