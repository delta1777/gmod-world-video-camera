@echo off
rem Usage: build.bat win64   or   build.bat win32     (Visual Studio 2022 with C++)
rem Result: out\gmcl_vcam_win64.dll / out\gmcl_vcam_win32.dll, copy it to garrysmod\lua\bin
cd /d "%~dp0"
set V=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build
set F=/nologo /std:c++17 /O2 /MT /EHsc /utf-8 /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 /DNTDDI_VERSION=0x0A00000B
set L=mfplat.lib mfreadwrite.lib mfuuid.lib mf.lib ole32.lib oleaut32.lib mmdevapi.lib windowscodecs.lib shell32.lib user32.lib uuid.lib
if "%1"=="win32" (call "%V%\vcvarsamd64_x86.bat" >nul) else (call "%V%\vcvars64.bat" >nul)
if not exist out\%1 mkdir out\%1
cl %F% /LD module.cpp /Foout\%1\ /Fe:out\gmcl_vcam_%1.dll /link %L%
