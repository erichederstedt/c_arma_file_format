@echo off
rem test.bat                      builds, then runs every test executable
rem test.bat pbo                  builds, then runs build\test_pbo.exe
rem test.bat pbo test_a test_b    only those tests of the package
rem
rem Tests that need game data or BI's tools skip themselves when those are missing (see tests\testdata.c).

setlocal

call "%~dp0build.bat"
if errorlevel 1 exit /b 1

pushd "%~dp0.."
set FAILED=0

if "%~1"=="" goto all

set PACKAGE=%~1
shift
set ARGS=
:collect
if "%~1"=="" goto run_one
set ARGS=%ARGS% %1
shift
goto collect
:run_one
echo ==== test_%PACKAGE%
build\test_%PACKAGE%.exe %ARGS%
if errorlevel 1 set FAILED=1
goto done

:all
for %%T in (build\test_*.exe) do (
    echo ==== %%~nT
    "%%T"
    if errorlevel 1 set FAILED=1
)

:done
popd
if "%FAILED%"=="1" (
    echo TESTS FAILED
    exit /b 1
)
echo ALL TESTS PASSED
exit /b 0
