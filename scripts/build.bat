@echo off
rem build.bat          builds build\arma.lib, the test executables (build\test_*.exe), the tools and the examples
rem build.bat debug    the same, unoptimised
rem
rem Library sources are every .c under src; the public headers are in include, third-party code in external.
rem The library, tests and tools also see src (for the internal headers in src\utils); the examples only include.
rem Source file names must be unique across folders, because the objects all go to one folder: name a
rem package's files after it (pbo_write.c, paa_write.c ...).

setlocal enabledelayedexpansion

where /q cl
if errorlevel 1 call "%~dp0run_vcvar.bat" >nul 2>nul

pushd "%~dp0.."

set OPT=/O2
if /i "%~1"=="debug" set OPT=/Od

set CFLAGS=/nologo /W4 /WX /Z7 %OPT% /utf-8 /D_CRT_SECURE_NO_WARNINGS /I include /I external
set LIBS=Shell32.lib Advapi32.lib

if not exist build\obj\lib mkdir build\obj\lib
if not exist build\obj\exe mkdir build\obj\exe
del /q build\obj\lib\*.obj 1>nul 2>nul

rem ---- library ----
set SRC_FILES=
for /r "src" %%I in (*.c) do set SRC_FILES=!SRC_FILES! "%%~fI"
cl %CFLAGS% /I src /c /MP /Fo:build\obj\lib\ %SRC_FILES%
if errorlevel 1 goto failed
lib /nologo /OUT:build\arma.lib build\obj\lib\*.obj
if errorlevel 1 goto failed

rem ---- tests ----
for %%T in (Tests\test_*.c) do (
    cl %CFLAGS% /I src /I Tests "%%T" /Fo:build\obj\exe\ /Fe:build\%%~nT.exe /link /NOLOGO build\arma.lib %LIBS%
    if errorlevel 1 goto failed
)

rem ---- tools ----
if exist Tools (
    for %%T in (Tools\*.c) do (
        cl %CFLAGS% /I src "%%T" external\cargs.c /Fo:build\obj\exe\ /Fe:build\%%~nT.exe /link /NOLOGO build\arma.lib %LIBS%
        if errorlevel 1 goto failed
    )
)

rem ---- examples ----
if exist Examples (
    for %%T in (Examples\*.c) do (
        cl %CFLAGS% "%%T" /Fo:build\obj\exe\ /Fe:build\%%~nT.exe /link /NOLOGO build\arma.lib %LIBS%
        if errorlevel 1 goto failed
    )
)

popd
endlocal
exit /b 0

:failed
echo BUILD FAILED
popd
endlocal
exit /b 1
