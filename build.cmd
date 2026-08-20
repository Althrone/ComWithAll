@echo off
rem ============================================================
rem  ComWithAll build script (CMake + MinGW-W64)
rem  Usage: build.cmd            -> Release (bin\)
rem         build.cmd debug      -> Debug   (bin_debug\, gdb)
rem
rem  First full build takes about 20-30 sec (parallel), be patient.
rem  Subsequent incremental builds take only a few seconds.
rem ============================================================
set MINGW_BIN=D:/Software/Work/Qt/Qt5.14.2/Tools/mingw730_64/bin
set CMAKE=D:/Software/Work/CMake/bin/cmake.exe
set ROOT=%~dp0
set BUILD_TYPE=Release
if /i "%~1"=="debug" set BUILD_TYPE=Debug
if /i "%BUILD_TYPE%"=="Debug" ( set BUILD_DIR=build_debug ) else ( set BUILD_DIR=build_release )

pushd "%ROOT%"

if not exist "%CMAKE%" (
    echo ERROR: CMake not found: %CMAKE%
    popd
    exit /b 1
)

if not exist "%MINGW_BIN%/gcc.exe" (
    echo ERROR: MinGW gcc not found: %MINGW_BIN%/gcc.exe
    popd
    exit /b 1
)

echo === Configure [%BUILD_TYPE%] ===
"%CMAKE%" -S . -B %BUILD_DIR% -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=%BUILD_TYPE% -DCMAKE_MAKE_PROGRAM="%MINGW_BIN%/mingw32-make.exe" -DCMAKE_C_COMPILER="%MINGW_BIN%/gcc.exe" -DMINGW_BIN="%MINGW_BIN%"
if errorlevel 1 goto :err

echo === Build [%BUILD_TYPE%] (parallel, first time ~20-30 sec) ===
"%CMAKE%" --build %BUILD_DIR% --parallel
if errorlevel 1 goto :err

echo.
if /i "%BUILD_TYPE%"=="Debug" (
    echo SUCCESS: bin_debug\comwithall.exe  ^(gdb debug symbols^)
) else (
    echo SUCCESS: bin\comwithall.exe
)
popd
goto :eof

:err
echo BUILD FAILED! See errors above.
popd
exit /b 1



