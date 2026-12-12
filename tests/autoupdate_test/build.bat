@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat" >nul 2>&1
cd /d %~dp0..\..
cl /nologo /std:c++20 /EHsc /MT /O2 /utf-8 /DUNICODE /D_UNICODE /DNOMINMAX tests\autoupdate_test\main.cpp build\obj\core\*.obj /Fe:tests\autoupdate_test\autoupdate_test.exe /Fotests\autoupdate_test\ /link user32.lib gdi32.lib advapi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib winhttp.lib crypt32.lib bcrypt.lib windowscodecs.lib version.lib comdlg32.lib shlwapi.lib >nul || exit /b 1
echo built
