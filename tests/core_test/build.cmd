@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d "%~dp0"
if not exist obj mkdir obj
cl /nologo /std:c++20 /EHsc /MT /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX /Foobj\ /Fe:core_test.exe core_test.cpp ..\..\src\core\nexus.cpp ..\..\src\core\platform.cpp ..\..\src\core\util.cpp ..\..\src\core\json.cpp ..\..\src\core\http.cpp
