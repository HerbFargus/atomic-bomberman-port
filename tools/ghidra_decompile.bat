@echo off
rem Decompile functions (names or 0x addresses) from the analysed project to out\decomp_sample.c
rem   tools\ghidra_decompile.bat 0x41c1ab ani_41c1ab ...
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -readOnly -scriptPath "%ROOT%\tools" -postScript DecompileSample.java "%ROOT%\out\decomp_sample.c" %*
