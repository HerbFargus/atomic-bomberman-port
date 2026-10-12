@echo off
rem Re-register __watcall (after editing AddWatcall.java) on the existing project.
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -scriptPath "%ROOT%\tools" -postScript AddWatcall.java
