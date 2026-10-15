@echo off
rem Builds test\build\fuzz.exe (32-bit): the rewrites (hook\rw_*.cpp) against their originals in BM95.EXE.
rem Linked at 0x30000000 so 0x400000 stays free for BM95.EXE. Run from the repository root:
rem   test\build\fuzz.exe [out\bm95.exe] [target ...] [-n iterations] [-seed s]
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
if not exist "%~dp0build" mkdir "%~dp0build"
set NASM=%LOCALAPPDATA%\bin\NASM\nasm.exe
if not exist "%NASM%" set NASM=nasm
"%NASM%" -f win32 -o "%~dp0build\x87_math.obj" "%~dp0..\hook\x87_math.asm" || exit /b 1
"%NASM%" -f win32 -o "%~dp0build\gnw_asm.obj" "%~dp0..\hook\gnw_asm.asm" || exit /b 1
"%NASM%" -f win32 -o "%~dp0build\x87shim.obj" "%~dp0x87shim.asm" || exit /b 1
cl /nologo /O2 /arch:IA32 /MT /W3 /EHa /std:c++17 /DBMPORT_FUZZ "%~dp0fuzz.cpp" "%~dp0fuzz_targets.cpp" "%~dp0fuzz_stubs.cpp" "%~dp0fuzz_dsound.cpp" "%~dp0fuzz_joy.cpp" "%~dp0..\hook\rw_*.cpp" "%~dp0build\x87_math.obj" "%~dp0build\gnw_asm.obj" "%~dp0build\x87shim.obj" /Fo"%~dp0build\\" /link /OUT:"%~dp0build\fuzz.exe" /MACHINE:X86 /BASE:0x30000000 /FIXED /DYNAMICBASE:NO kernel32.lib user32.lib || exit /b 1
