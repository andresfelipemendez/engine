@echo off
if not exist out mkdir out
cl /nologo /std:c11 /W4 /Zi devenv.c /Fe:devenv.exe /Fo:out\ /Fd:out\ || exit /b 1
