@echo off
rem Decompile every function to out\decomp\ and write out\callgraph.csv (tools\ExportDecomp.java).
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -readOnly -scriptPath "%ROOT%\tools" -postScript ExportDecomp.java "%ROOT%\out"
