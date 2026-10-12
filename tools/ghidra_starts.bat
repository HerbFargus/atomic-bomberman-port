@echo off
rem Create the functions listed in out\extra_starts.txt (tools\find_starts.py), re-analyse, re-export.
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -scriptPath "%ROOT%\tools" -postScript CreateFunctions.java "%ROOT%\out\extra_starts.txt" -postScript ExportFunctions.java "%ROOT%\out\functions.csv"
