@echo off
rem Export every function's recovered signature to out\signatures.csv (tools\ExportSignatures.java).
for %%I in ("%~dp0..") do set ROOT=%%~fI
for %%I in ("%~dp0..\..\ghidra\ghidra_12.1.4_PUBLIC") do set GHIDRA=%%~fI
call "%GHIDRA%\support\analyzeHeadless.bat" "%ROOT%\out\ghidra" Bomberman -process bm95.exe -noanalysis -readOnly -scriptPath "%ROOT%\tools" -postScript ExportSignatures.java "%ROOT%\out\signatures.csv"
