@echo off
rem Builds hook\build\dinput.dll (32-bit) with the Visual Studio Build Tools, against SDL2 in ..\..\sdl2.
rem The assembly (x87_math.asm, gnw_asm.asm) needs NASM: winget install NASM.NASM (found in %LOCALAPPDATA%\bin\NASM, else on PATH).
rem SDL2.dll is delay-loaded: the DLL works without it (no gamepads), and it is copied next to the build.
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set SDL=%~dp0..\..\sdl2\SDL2-2.32.10
if not exist "%~dp0build" mkdir "%~dp0build"
set NASM=%LOCALAPPDATA%\bin\NASM\nasm.exe
if not exist "%NASM%" set NASM=nasm
"%NASM%" -f win32 -o "%~dp0build\x87_math.obj" "%~dp0x87_math.asm" || exit /b 1
"%NASM%" -f win32 -o "%~dp0build\gnw_asm.obj" "%~dp0gnw_asm.asm" || exit /b 1
cl /nologo /O2 /arch:IA32 /MT /LD /W3 /EHsc /std:c++17 /I"%SDL%\include" "%~dp0bmport.cpp" "%~dp0display.cpp" "%~dp0input.cpp" "%~dp0net.cpp" "%~dp0audio.cpp" "%~dp0session.cpp" "%~dp0rw_*.cpp" "%~dp0port.cpp" "%~dp0osreplay.cpp" "%~dp0plat_kernel32.cpp" "%~dp0plat_winmm.cpp" "%~dp0plat_net.cpp" "%~dp0plat_user32.cpp" "%~dp0build\x87_math.obj" "%~dp0build\gnw_asm.obj" /Fo"%~dp0build\\" /link /DEF:"%~dp0bmport.def" /OUT:"%~dp0build\dinput.dll" /MAP:"%~dp0build\dinput.map" /MACHINE:X86 kernel32.lib user32.lib gdi32.lib opengl32.lib dxguid.lib winmm.lib ws2_32.lib "%SDL%\lib\x86\SDL2.lib" delayimp.lib /DELAYLOAD:SDL2.dll || exit /b 1
copy /y "%SDL%\lib\x86\SDL2.dll" "%~dp0build\SDL2.dll" >nul
