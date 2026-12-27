@echo off
rem Local MSVC build (x64) in build\: DeblendS.dll and core_test.dll for test\test_core.py
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
set FLAGS=/nologo /O2 /EHsc /std:c++17 /fp:precise /W4 /MT /DNDEBUG /Isrc /Iinclude\vapoursynth
set CORE=src\core\cadence.cpp src\core\decision.cpp src\core\picture.cpp
cl %FLAGS% /LD test\core_api.cpp %CORE% /Fobuild\ /Fdbuild\ /Febuild\core_test.dll /link /NOLOGO || exit /b 1
cl %FLAGS% /LD src\vs_plugin.cpp src\statsfile.cpp %CORE% /Fobuild\ /Fdbuild\ /Febuild\DeblendS.dll /link /NOLOGO || exit /b 1
