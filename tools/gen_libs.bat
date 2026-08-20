@echo off
rem ============================================================
rem  Generate MinGW import libraries for libcserialport.dll / zlgcan.dll
rem  Requires gendef.exe / dlltool.exe (MinGW-W64)
rem ============================================================
set BIN=D:\Software\Work\Qt\Qt5.14.2\Tools\mingw730_64\bin
set ROOT=%~dp0..
if not exist "%ROOT%\lib" mkdir "%ROOT%\lib"

pushd "%ROOT%"
"%BIN%\gendef.exe" libcserialport.dll
"%BIN%\gendef.exe" zlgcan_x64\zlgcan.dll
"%BIN%\dlltool.exe" -d libcserialport.def -l lib\libcserialport.a -D libcserialport.dll
"%BIN%\dlltool.exe" -d zlgcan.def -l lib\libzlgcan.a -D zlgcan.dll
del libcserialport.def zlgcan.def
popd
echo Import libs generated: lib\libcserialport.a lib\libzlgcan.a

