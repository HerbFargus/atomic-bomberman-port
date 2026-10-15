@echo off
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
cl /nologo /Zs /O2 /arch:IA32 /MT /W3 /EHsc /std:c++17 /I"%~dp0..\..\sdl2\SDL2-2.32.10\include" %*
