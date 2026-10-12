@echo off
rem Import out\bm95.exe into a Ghidra project at out\ghidra (registering __watcall first), then export
rem the function list to out\functions.csv.
rem   tools\ghidra_import.bat [path\to\ghidra]
set GHIDRA=%~1
if "%GHIDRA%"=="" for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
for %%I in ("%~dp0..") do set ROOT=%%~fI
if not exist "%ROOT%\out\ghidra" mkdir "%ROOT%\out\ghidra"
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -import "%ROOT%\out\bm95.exe" -overwrite -scriptPath "%ROOT%\tools" -preScript AddWatcall.java -postScript ExportFunctions.java "%ROOT%\out\functions.csv" -max-cpu 8
