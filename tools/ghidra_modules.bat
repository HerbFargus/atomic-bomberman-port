@echo off
rem Apply out\modules.csv (calling conventions, module names, comments) to the Ghidra project.
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -scriptPath "%ROOT%\tools" -postScript ApplyModules.java "%ROOT%\out\modules.csv"
