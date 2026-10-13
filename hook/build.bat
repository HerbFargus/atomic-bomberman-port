@echo off
rem Builds hook\build\dinput.dll (32-bit) with the Visual Studio Build Tools.
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
if not exist "%~dp0build" mkdir "%~dp0build"
cl /nologo /O2 /arch:IA32 /MT /LD /W3 /EHsc /std:c++17 "%~dp0bmport.cpp" "%~dp0display.cpp" /Fo"%~dp0build\\" /link /DEF:"%~dp0bmport.def" /OUT:"%~dp0build\dinput.dll" /MACHINE:X86 kernel32.lib user32.lib gdi32.lib opengl32.lib || exit /b 1
