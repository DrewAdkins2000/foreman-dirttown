@echo off
rem Builds the Dirt Town Mod Manager with Visual Studio 2022 (MSVC, x64, static runtime):
rem   build\out\dt_modmanager.dll     the in-game manager (a code mod for the Dirt Town Mod Loader)
rem   build\out\DirtTownModManager.exe the desktop app (nxm:// handler, applies changes after the game closes)
rem   dist\ForemanSetup.exe            the installer (build_setup.bat packs build\payload into it)
setlocal enabledelayedexpansion
cd /d "%~dp0"

if not defined VCINSTALLDIR (
  set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
  set "VSDIR="
  if exist "!VSWHERE!" for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
  if not defined VSDIR set "VSDIR=%ProgramFiles%\Microsoft Visual Studio\2022\Community"
  call "!VSDIR!\VC\Auxiliary\Build\vcvars64.bat" >nul || (echo vcvars64.bat not found & exit /b 1)
)

set IMGUI=third_party\imgui
set CXXFLAGS=/nologo /std:c++20 /EHsc /MT /O2 /Zi /W3 /utf-8 /MP /DUNICODE /D_UNICODE /DNOMINMAX /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS
set GAMECFG=/I%IMGUI% /Isdk /DIMGUI_USER_CONFIG="\"../../sdk/imconfig_game.h\""
set DESKCFG=/I%IMGUI% /I%IMGUI%\backends /DNDEBUG
set LIBS=user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib winhttp.lib crypt32.lib bcrypt.lib windowscodecs.lib version.lib comdlg32.lib shlwapi.lib

for %%d in (build\obj\core build\obj\imgui_game build\obj\imgui_desk build\obj\ui_game build\obj\ui_desk build\obj\mod build\obj\app build\out) do if not exist %%d mkdir %%d

echo == core
cl %CXXFLAGS% /c /Fobuild\obj\core\ /Fdbuild\obj\core\ src\core\util.cpp src\core\json.cpp src\core\http.cpp src\core\nexus.cpp src\core\platform.cpp src\core\modlib.cpp src\core\manager.cpp src\core\packs.cpp src\core\gamemods.cpp src\core\bbcode.cpp || goto :fail

echo == Dear ImGui (the game's build settings)
if not exist build\obj\imgui_game\imgui.obj (
  cl %CXXFLAGS% /w %GAMECFG% /c /Fobuild\obj\imgui_game\ /Fdbuild\obj\imgui_game\ %IMGUI%\imgui.cpp %IMGUI%\imgui_draw.cpp %IMGUI%\imgui_tables.cpp %IMGUI%\imgui_widgets.cpp || goto :fail
)
echo == Dear ImGui (desktop)
if not exist build\obj\imgui_desk\imgui.obj (
  cl %CXXFLAGS% /w %DESKCFG% /c /Fobuild\obj\imgui_desk\ /Fdbuild\obj\imgui_desk\ %IMGUI%\imgui.cpp %IMGUI%\imgui_draw.cpp %IMGUI%\imgui_tables.cpp %IMGUI%\imgui_widgets.cpp %IMGUI%\backends\imgui_impl_win32.cpp %IMGUI%\backends\imgui_impl_dx11.cpp || goto :fail
)

echo == UI
cl %CXXFLAGS% %GAMECFG% /c /Fobuild\obj\ui_game\ /Fdbuild\obj\ui_game\ src\ui\manager_ui.cpp src\ui\textures.cpp || goto :fail
cl %CXXFLAGS% %DESKCFG% /c /Fobuild\obj\ui_desk\ /Fdbuild\obj\ui_desk\ src\ui\manager_ui.cpp src\ui\textures.cpp || goto :fail

echo == dt_modmanager.dll
cl %CXXFLAGS% %GAMECFG% /c /Fobuild\obj\mod\ /Fdbuild\obj\mod\ src\mod\dt_modmanager.cpp || goto :fail
rc /nologo /fo build\obj\mod\version.res src\mod\version.rc || goto :fail
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /OUT:build\out\dt_modmanager.dll /PDB:build\out\dt_modmanager.pdb build\obj\mod\*.obj build\obj\mod\version.res build\obj\core\*.obj build\obj\ui_game\*.obj build\obj\imgui_game\*.obj %LIBS% || goto :fail

echo == Foreman (version.dll)
if not exist build\obj\loader mkdir build\obj\loader
cl %CXXFLAGS% %GAMECFG% /Isrc\loader /c /Fobuild\obj\loader\ /Fdbuild\obj\loader\ src\loader\loader.cpp src\loader\frame.cpp src\loader\api.cpp src\loader\spawner.cpp src\loader\mouse.cpp src\loader\compat.cpp || goto :fail
rc /nologo /fo build\obj\loader\version.res src\loader\version.rc || goto :fail
link /nologo /DLL /DEBUG /OPT:REF /OPT:ICF /DEF:src\loader\version.def /OUT:build\out\version.dll /PDB:build\out\foreman.pdb build\obj\loader\*.obj build\obj\loader\version.res build\obj\core\util.obj build\obj\core\json.obj build\obj\core\modlib.obj build\obj\core\gamemods.obj build\obj\imgui_game\*.obj %LIBS% || goto :fail

echo == DirtTownModManager.exe
cl %CXXFLAGS% %DESKCFG% /c /Fobuild\obj\app\ /Fdbuild\obj\app\ src\app\app_main.cpp src\host\dx11_host.cpp || goto :fail
rc /nologo /fo build\obj\app\app.res src\app\app.rc || goto :fail
link /nologo /DEBUG /OPT:REF /OPT:ICF /SUBSYSTEM:WINDOWS /OUT:build\out\DirtTownModManager.exe /PDB:build\out\DirtTownModManager.pdb build\obj\app\*.obj build\obj\app\app.res build\obj\core\*.obj build\obj\ui_desk\*.obj build\obj\imgui_desk\*.obj %LIBS% d3d11.lib dxgi.lib d3dcompiler.lib dwmapi.lib imm32.lib || goto :fail

echo == payload
if exist build\payload rmdir /s /q build\payload
mkdir build\payload\game\mods\mod_manager build\payload\app
mkdir build\payload\game\mods\foreman
copy /y build\out\version.dll build\payload\game\ >nul || goto :fail
copy /y build\out\version.dll build\payload\game\mods\foreman\version.dll.spare >nul || goto :fail
xcopy /i /q /y package\foreman build\payload\game\mods\foreman >nul || goto :fail
copy /y sdk\foreman.h build\payload\game\mods\foreman\ >nul || goto :fail
copy /y sdk\modloader.h build\payload\game\mods\foreman\ >nul || goto :fail
copy /y build\out\dt_modmanager.dll build\payload\game\mods\mod_manager\ >nul || goto :fail
copy /y package\mod_manager\mod.toml build\payload\game\mods\mod_manager\ >nul || goto :fail
copy /y package\mod_manager\README.txt build\payload\game\mods\mod_manager\ >nul || goto :fail

copy /y package\mod_manager\finepoint_logo.png build\payload\game\mods\mod_manager\ >nul || goto :fail

copy /y package\mod_manager\finepoint_logo.png build\payload\app\ >nul || goto :fail

copy /y package\mod_manager\finepoint_logo.png build\out\ >nul || goto :fail
copy /y build\out\DirtTownModManager.exe build\payload\app\ >nul || goto :fail
copy /y package\mod_manager\README.txt build\payload\app\README.txt >nul || goto :fail
copy /y LICENSE build\payload\app\LICENSE.txt >nul || goto :fail

if not defined SKIP_SETUP if exist build_setup.bat (
  echo == setup
  call "%~dp0build_setup.bat" || goto :fail
)
echo.
echo Build OK.
exit /b 0

:fail
echo.
echo BUILD FAILED
exit /b 1
