@echo off
cd /d %~dp0
call "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars32.bat" >nul
cl /nologo /EHsc /O2 /MT /D_CRT_SECURE_NO_WARNINGS dds_roundtrip.cpp ..\dds.cpp /Fe:dds_roundtrip.exe d3d9.lib user32.lib

