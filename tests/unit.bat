@rem Builds and runs the tests in the folder unit. They don't need the game
@echo off
setlocal
for /f "usebackq delims=" %%i in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -property installationPath`) do call "%%i\VC\Auxiliary\Build\vcvars32.bat" >nul 2>nul
set out=%TEMP%\MixSets-test\unit
if not exist "%out%" mkdir "%out%"
set failed=0
for %%t in ("%~dp0unit\*Test.cpp") do call :run "%%t" "%%~nt"
exit /b %failed%

:run
@rem Without the manifest, Windows asks for admin rights if the name of a test contains a word like "patch" or "update"
cl /nologo /std:c++20 /EHsc /O2 /W4 %1 "/Fo%out%\\" "/Fe%out%\%~2.exe" /link /MANIFEST:EMBED "/MANIFESTUAC:level='asInvoker' uiAccess='false'" >"%out%\%~2.log" || (type "%out%\%~2.log" & set failed=1 & exit /b)
findstr /c:"warning" "%out%\%~2.log"
"%out%\%~2.exe" || set failed=1
exit /b
