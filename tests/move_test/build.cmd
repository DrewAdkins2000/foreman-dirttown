@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1 || call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cl /nologo /std:c++20 /EHsc /MT /O1 /utf-8 /Fe:%~dp0move_test.exe /Fo:%~dp0 %~dp0main.cpp %~dp0..\..\build\obj\core\util.obj %~dp0..\..\build\obj\core\i18n.obj %~dp0..\..\build\obj\core\json.obj user32.lib advapi32.lib shell32.lib ole32.lib crypt32.lib bcrypt.lib version.lib shlwapi.lib winhttp.lib >%~dp0build.log 2>&1 || (type %~dp0build.log & exit /b 1)
%~dp0move_test.exe
