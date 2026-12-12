@echo off
rem Builds dist\ForemanSetup.exe (Foreman - Dirt Town Mod Manager Setup): one exe with the ImGui wizard and the payload embedded.
rem   build_setup.bat [payloadFolder] [outputExe]
rem Defaults: payload = build\payload (filled by build.bat), output = dist\ForemanSetup.exe.
rem Needs MSVC (VS 2022); finds vcvars64.bat itself when cl.exe isn't on PATH.
setlocal EnableExtensions
set "ROOT=%~dp0"
if "%ROOT:~-1%"=="\" set "ROOT=%ROOT:~0,-1%"

set "PAYLOAD=%~1"
if "%PAYLOAD%"=="" set "PAYLOAD=%ROOT%\build\payload"
set "OUTEXE=%~2"
if "%OUTEXE%"=="" set "OUTEXE=%ROOT%\dist\ForemanSetup.exe"
set "OBJ=%ROOT%\build\setup_obj"
set "TOOLS=%ROOT%\build\tools"
set "IMGUI=%ROOT%\third_party\imgui"

rem ---- toolchain
where cl.exe >nul 2>nul
if not errorlevel 1 goto :havecl
set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
  for /f "usebackq delims=" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VCVARS=%%i\VC\Auxiliary\Build\vcvars64.bat"
)
if not defined VCVARS set "VCVARS=%ProgramFiles%\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
if not exist "%VCVARS%" (
  echo build_setup: ERROR: cannot find vcvars64.bat - run from a VS 2022 x64 developer prompt.
  exit /b 1
)
call "%VCVARS%" >nul 2>nul
where cl.exe >nul 2>nul
if errorlevel 1 (
  echo build_setup: ERROR: cl.exe still not found after vcvars64.bat
  exit /b 1
)
:havecl

rem ---- payload sanity
for %%f in ("game\version.dll" "game\mods\mod_manager\dt_modmanager.dll" "app\DirtTownModManager.exe") do (
  if not exist "%PAYLOAD%\%%~f" (
    echo build_setup: ERROR: payload is missing %PAYLOAD%\%%~f
    exit /b 1
  )
)

if not exist "%OBJ%" mkdir "%OBJ%" || goto :fail
if not exist "%TOOLS%" mkdir "%TOOLS%" || goto :fail
for %%d in ("%OUTEXE%") do if not exist "%%~dpd" mkdir "%%~dpd" || goto :fail

set "CFLAGS=/nologo /std:c++20 /EHsc /MT /O2 /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /DNDEBUG"

rem ---- 1. the packer
echo [1/4] pack_payload.exe
cl %CFLAGS% /Fo"%OBJ%\\" /Fe"%TOOLS%\pack_payload.exe" "%ROOT%\tools\pack_payload.cpp" /link /SUBSYSTEM:CONSOLE cabinet.lib >"%OBJ%\pack_build.log" 2>&1
if errorlevel 1 ( type "%OBJ%\pack_build.log" & goto :fail )

rem ---- 2. pack the payload
echo [2/4] packing %PAYLOAD%
"%TOOLS%\pack_payload.exe" "%PAYLOAD%" "%ROOT%\build\payload.bin" --store
if errorlevel 1 goto :fail

rem ---- 3. resources (run from src\setup: the .rc uses paths relative to it)
echo [3/4] setup.rc
pushd "%ROOT%\src\setup" || goto :fail
set "RCDEFS="
if "%LOOSE%"=="1" set "RCDEFS=/dNO_PAYLOAD"
rc /nologo %RCDEFS% /fo "%OBJ%\setup.res" setup.rc
set "RCERR=%ERRORLEVEL%"
popd
if not "%RCERR%"=="0" goto :fail

rem ---- 4. compile + link
echo [4/4] %OUTEXE%
cl %CFLAGS% /MP /I"%IMGUI%" /I"%IMGUI%\backends" /Fo"%OBJ%\\" /Fe"%OUTEXE%" ^
  "%ROOT%\src\setup\setup_main.cpp" "%ROOT%\src\host\dx11_host.cpp" ^
  "%ROOT%\src\core\util.cpp" "%ROOT%\src\core\json.cpp" "%ROOT%\src\core\platform.cpp" "%ROOT%\src\core\http.cpp" ^
  "%IMGUI%\imgui.cpp" "%IMGUI%\imgui_draw.cpp" "%IMGUI%\imgui_tables.cpp" "%IMGUI%\imgui_widgets.cpp" ^
  "%IMGUI%\backends\imgui_impl_win32.cpp" "%IMGUI%\backends\imgui_impl_dx11.cpp" ^
  "%OBJ%\setup.res" ^
  /link /SUBSYSTEM:WINDOWS /MANIFEST:NO /OPT:REF /OPT:ICF ^
  d3d11.lib dxgi.lib d3dcompiler.lib user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib ^
  advapi32.lib shlwapi.lib version.lib crypt32.lib bcrypt.lib cabinet.lib winhttp.lib windowscodecs.lib dwmapi.lib imm32.lib ^
  >"%OBJ%\setup_build.log" 2>&1
if errorlevel 1 ( type "%OBJ%\setup_build.log" & goto :fail )
findstr /i /c:"warning" "%OBJ%\setup_build.log"

echo build_setup: OK - %OUTEXE%
exit /b 0

:fail
echo.
echo build_setup: FAILED
exit /b 1
