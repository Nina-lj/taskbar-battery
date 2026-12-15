@echo off
setlocal
set ROOT=%~dp0
set CXX=
for /f "delims=" %%G in ('where g++ 2^>nul') do if not defined CXX set CXX=%%G
if not defined CXX (
  for /f "delims=" %%G in ('dir /b /s "%LOCALAPPDATA%\Microsoft\WinGet\Packages\g++.exe" 2^>nul') do if not defined CXX set CXX=%%G
)
if not defined CXX (
  echo g++ not found. Install WinLibs POSIX UCRT.
  exit /b 1
)
if not exist "%ROOT%dist\stage" mkdir "%ROOT%dist\stage"
for %%D in ("%CXX%") do set BIN=%%~dpD
"%BIN%windres.exe" -I"%ROOT%src" -c 65001 -O coff "%ROOT%src\app.rc" -o "%ROOT%dist\stage\app.res.o"
if errorlevel 1 exit /b 1
"%CXX%" -std=c++20 -O2 -municode -mwindows -DUNICODE -D_UNICODE -I"%ROOT%src" "%ROOT%dist\stage\app.res.o" ^
  "%ROOT%src\main.cpp" "%ROOT%src\watch.cpp" "%ROOT%src\strip.cpp" "%ROOT%src\flyout.cpp" "%ROOT%src\menu.cpp" "%ROOT%src\state.cpp" ^
  "%ROOT%src\hid.cpp" "%ROOT%src\poll.cpp" "%ROOT%src\log.cpp" "%ROOT%src\settings.cpp" ^
  "%ROOT%src\sora.cpp" "%ROOT%src\dualsense.cpp" "%ROOT%src\xbox.cpp" "%ROOT%src\btdev.cpp" ^
  "%ROOT%src\audio_mix.cpp" "%ROOT%src\vendors.cpp" "%ROOT%src\catalog.cpp" "%ROOT%src\mice.cpp" ^
  "%ROOT%src\audio_drv.cpp" "%ROOT%src\more.cpp" ^
  -o "%ROOT%dist\stage\TaskbarBattery.exe" ^
  -static ^
  -lhid -lsetupapi -lgdi32 -lgdiplus -luser32 -lole32 -luuid -lcfgmgr32 -lshell32 -lws2_32 -lbthprops -ldwmapi -luxtheme -lwinhttp
if errorlevel 1 exit /b 1
echo built %ROOT%dist\stage\TaskbarBattery.exe
