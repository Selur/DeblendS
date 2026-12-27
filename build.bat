@echo off
rem Local MSVC build (x64) in build\: DeblendS.dll for AviSynth+ and VapourSynth, core_test.dll for test\test_core.py, kernels_test.exe
setlocal
call "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
cd /d "%~dp0"
if not exist build mkdir build
set FLAGS=/nologo /O2 /EHsc /std:c++17 /fp:precise /W4 /MT /DNDEBUG /DDEBLENDS_X86 /MP /Isrc /Iinclude\vapoursynth /Iinclude\avisynth /Fobuild\ /Fdbuild\
cl %FLAGS% /arch:AVX /c src\core\kernels_avx.cpp || exit /b 1
cl %FLAGS% /arch:AVX2 /c src\core\kernels_avx2.cpp || exit /b 1
cl %FLAGS% /arch:AVX512 /c src\core\kernels_avx512.cpp || exit /b 1
set CORE=src\core\cadence.cpp src\core\decision.cpp src\core\detection.cpp src\core\overlay.cpp src\core\picture.cpp src\core\cpu.cpp ^
  src\core\kernels_c.cpp src\core\kernels_sse2.cpp src\core\kernels_sse41.cpp ^
  build\kernels_avx.obj build\kernels_avx2.obj build\kernels_avx512.obj
cl %FLAGS% /LD test\core_api.cpp %CORE% /Febuild\core_test.dll /link /NOLOGO || exit /b 1
cl %FLAGS% /LD src\avs_plugin.cpp src\vs_plugin.cpp src\statsfile.cpp %CORE% /Febuild\DeblendS.dll /link /NOLOGO || exit /b 1
cl %FLAGS% test\kernels_test.cpp %CORE% /Febuild\kernels_test.exe /link /NOLOGO || exit /b 1
