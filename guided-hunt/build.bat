@echo off
rem Guided Hunt - build the ReShade add-on (x64 MSVC). Output: cotw_guidedhunt.addon64
rem
rem Needs the ReShade SDK headers (MIT, https://github.com/crosire/reshade):
rem   SDK\include\reshade.hpp, reshade_events.hpp, reshade_overlay.hpp
rem   SDK\imgui\imgui.h            (Dear ImGui 1.92.50 - the add-on checks the version)
rem Optional environment overrides:
rem   VCVARS = full path of vcvars64.bat (default: Visual Studio 2022/2026 Community)
rem   SDK    = folder that has include\reshade.hpp and imgui\imgui.h (default: ..\reference\reshade-sdk)
setlocal
if not defined VCVARS (
  if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS (
  if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS (
  echo vcvars64.bat not found - set the VCVARS environment variable and run again.
  exit /b 1
)
call "%VCVARS%"
if errorlevel 1 exit /b 1
cd /d "%~dp0"
if not defined SDK set "SDK=%~dp0..\reference\reshade-sdk"
if not exist "%SDK%\include\reshade.hpp" (
  echo ReShade SDK not found at "%SDK%" - set the SDK environment variable and run again.
  exit /b 1
)
cl /nologo /O2 /std:c++17 /EHsc /MT /LD /I "%SDK%\include" /I "%SDK%\imgui" cotw_guidedhunt_addon.cpp /Fe:cotw_guidedhunt.addon64 /link user32.lib
if errorlevel 1 exit /b 1
echo BUILD OK
