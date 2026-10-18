@echo off
rem Builds test\build\plat_test.exe (32-bit): the platform API's shims against the real Windows functions --
rem kernel32 (hook\plat_kernel32.cpp, in scratch folders under %TEMP%) and winmm (hook\plat_winmm.cpp: the clock,
rem the periods, the multimedia timer, the joysticks over SDL2, which is delay-loaded and copied next to the test).
rem Run: test\build\plat_test.exe [-seed n] [-steps n] [-runs n] [-v] [-winmm]
rem Also test\build\net_test.exe: the sockets (hook\plat_net.cpp) over 127.0.0.1 and broadcast, against real Winsock.
rem Run: test\build\net_test.exe [-v] [-save transcript.txt] [-expect transcript.txt]
rem Also test\build\sdl_input_test.exe: the window and input shims (hook\plat_user32.cpp) on hidden SDL windows.
rem Run: test\build\sdl_input_test.exe [-v]
call "C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvarsall.bat" x86 >nul || exit /b 1
set SDL=%~dp0..\..\sdl2\SDL2-2.32.10
if not exist "%~dp0build\plat" mkdir "%~dp0build\plat"
if not exist "%~dp0build\net" mkdir "%~dp0build\net"
cl /nologo /O2 /arch:IA32 /MT /W3 /EHsc /std:c++17 /DPLAT_STANDALONE /I"%SDL%\include" "%~dp0plat_test.cpp" "%~dp0..\hook\plat_kernel32.cpp" "%~dp0..\hook\plat_winmm.cpp" /Fo"%~dp0build\plat\\" /link /OUT:"%~dp0build\plat_test.exe" /MACHINE:X86 kernel32.lib user32.lib winmm.lib "%SDL%\lib\x86\SDL2.lib" delayimp.lib /DELAYLOAD:SDL2.dll || exit /b 1
cl /nologo /O2 /arch:IA32 /MT /W3 /EHsc /std:c++17 /DPLAT_STANDALONE /I"%SDL%\include" "%~dp0net_test.cpp" "%~dp0..\hook\plat_net.cpp" "%~dp0..\hook\plat_kernel32.cpp" "%~dp0..\hook\plat_winmm.cpp" /Fo"%~dp0build\net\\" /link /OUT:"%~dp0build\net_test.exe" /MACHINE:X86 kernel32.lib user32.lib winmm.lib ws2_32.lib "%SDL%\lib\x86\SDL2.lib" delayimp.lib /DELAYLOAD:SDL2.dll || exit /b 1
if not exist "%~dp0build\sdlin" mkdir "%~dp0build\sdlin"
cl /nologo /O2 /arch:IA32 /MT /W3 /EHsc /std:c++17 /DPLAT_STANDALONE /I"%SDL%\include" "%~dp0sdl_input_test.cpp" "%~dp0..\hook\plat_user32.cpp" "%~dp0..\hook\plat_kernel32.cpp" "%~dp0..\hook\plat_winmm.cpp" /Fo"%~dp0build\sdlin\\" /link /OUT:"%~dp0build\sdl_input_test.exe" /MACHINE:X86 kernel32.lib user32.lib winmm.lib "%SDL%\lib\x86\SDL2.lib" delayimp.lib /DELAYLOAD:SDL2.dll || exit /b 1
copy /y "%SDL%\lib\x86\SDL2.dll" "%~dp0build\SDL2.dll" >nul
