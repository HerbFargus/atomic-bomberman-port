@echo off
rem Builds hook\build\bmport.exe (32-bit): the standalone engine (stage 2.8c). The same sources as the hook DLL
rem (hook\build.bat) plus hook\standalone.cpp, compiled with BMPORT_STANDALONE into their own objects (hook\build\exe).
rem Linked at 0x20000000 (fixed, no relocations) so the game's 0x400000-0x4b3000 is free for BM95.EXE; a GUI program
rem like BM95.EXE (main as the entry); the stack committed whole (1 MB: the runtime's stack check compares against the
rem low end the start-up reads). SDL2.dll is delay-loaded and copied next to the build, as for the DLL.
rem Run: bmport.exe [--game <folder>] [arguments]    or    bmport.exe --check [<path to BM95.EXE>] [-v]
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set SDL=%~dp0..\..\sdl2\SDL2-2.32.10
if not exist "%~dp0build\exe" mkdir "%~dp0build\exe"
set NASM=%LOCALAPPDATA%\bin\NASM\nasm.exe
if not exist "%NASM%" set NASM=nasm
"%NASM%" -f win32 -o "%~dp0build\exe\x87_math.obj" "%~dp0x87_math.asm" || exit /b 1
"%NASM%" -f win32 -o "%~dp0build\exe\gnw_asm.obj" "%~dp0gnw_asm.asm" || exit /b 1
cl /nologo /O2 /arch:IA32 /MT /W3 /EHsc /std:c++17 /DBMPORT_STANDALONE /I"%SDL%\include" "%~dp0standalone.cpp" "%~dp0bmport.cpp" "%~dp0display.cpp" "%~dp0input.cpp" "%~dp0net.cpp" "%~dp0audio.cpp" "%~dp0session.cpp" "%~dp0rw_*.cpp" "%~dp0port.cpp" "%~dp0osreplay.cpp" "%~dp0plat_kernel32.cpp" "%~dp0plat_winmm.cpp" "%~dp0plat_net.cpp" "%~dp0plat_user32.cpp" "%~dp0build\exe\x87_math.obj" "%~dp0build\exe\gnw_asm.obj" /Fo"%~dp0build\exe\\" /link /OUT:"%~dp0build\bmport.exe" /MAP:"%~dp0build\bmport.map" /MACHINE:X86 /SUBSYSTEM:WINDOWS /ENTRY:mainCRTStartup /BASE:0x20000000 /FIXED /DYNAMICBASE:NO /STACK:0x100000,0x100000 kernel32.lib user32.lib gdi32.lib opengl32.lib dxguid.lib winmm.lib ws2_32.lib "%SDL%\lib\x86\SDL2.lib" delayimp.lib /DELAYLOAD:SDL2.dll || exit /b 1
copy /y "%SDL%\lib\x86\SDL2.dll" "%~dp0build\SDL2.dll" >nul
