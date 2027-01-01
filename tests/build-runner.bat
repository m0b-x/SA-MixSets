@rem Builds the test runner. %1 = folder for the results
@call "%VCVARS32%" >nul 2>nul
@cd /d "%~dp0runner"
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /LD /D_CRT_SECURE_NO_WARNINGS TestRunner.cpp "/Fo%~1\\" "/Fe%~1\TestRunner.dll" /link user32.lib gdi32.lib gdiplus.lib dbghelp.lib psapi.lib ole32.lib || exit /b 1
cl /nologo /std:c++20 /EHsc /O2 /MT /W3 /D_CRT_SECURE_NO_WARNINGS Launcher.cpp "/Fo%~1\\" "/Fe%~1\Launcher.exe" /link user32.lib || exit /b 1
