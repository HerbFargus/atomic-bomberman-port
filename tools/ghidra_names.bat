@echo off
rem Apply out\names.csv and tools\names\*_globals.csv to the Ghidra project (tools\ApplyNames.java).
rem Run tools\autoname.py first.
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -scriptPath "%ROOT%\tools" -postScript ApplyNames.java "%ROOT%"
