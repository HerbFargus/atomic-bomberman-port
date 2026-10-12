@echo off
rem Rebuild out\ghidra from scratch with everything known so far: __watcall, the function starts in
rem out\all_starts.txt, conventions and module names from out\modules.csv, then a full analysis with
rem parameter recovery, and a fresh out\functions.csv.
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
if not exist "%ROOT%\out\ghidra" mkdir "%ROOT%\out\ghidra"
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -import "%ROOT%\out\bm95.exe" -overwrite -scriptPath "%ROOT%\tools" -preScript AddWatcall.java -preScript CreateFunctions.java "%ROOT%\out\all_starts.txt" -preScript ApplyModules.java "%ROOT%\out\modules.csv" -preScript EnableParamId.java -postScript ExportFunctions.java "%ROOT%\out\functions.csv" -max-cpu 8
