@echo off
if not exist out mkdir out
cl /nologo /std:c11 /W4 /Zi build.c /Fe:build.exe /Fo:out\ /Fd:out\ || exit /b 1
build.exe %*
