@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul
cd /d %~dp0
cl /nologo /std:c++20 /EHsc /MT /O2 /W3 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX main.cpp ..\..\src\core\modlib.cpp ..\..\src\core\util.cpp ..\..\src\core\json.cpp /Fe:modlib_test.exe /link user32.lib advapi32.lib 2>&1 | findstr /v /c:"Generating Code" 
