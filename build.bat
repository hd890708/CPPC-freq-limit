@echo off
setlocal
where cl >nul 2>nul
if errorlevel 1 (
  echo Run this from "x64 Native Tools Command Prompt for VS 2022".
  exit /b 1
)
if not exist build mkdir build
cl /nologo /std:c++17 /EHsc /W4 /O2 /DUNICODE /D_UNICODE src\main.cpp /Fe:build\RyzenCppcInspector.exe /link PowrProf.lib
if errorlevel 1 exit /b 1
echo.
echo Built: build\RyzenCppcInspector.exe
