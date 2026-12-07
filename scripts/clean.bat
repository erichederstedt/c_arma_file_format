@echo off
rem Removes the build output folder.

pushd "%~dp0.."
if exist build rmdir /s /q build
popd
