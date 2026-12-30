@echo off
call "%~1" >nul || exit /b 1
cl /nologo /std:c++20 /O2 /EHsc /MT /utf-8 /DUNICODE /D_UNICODE "%~dp0shell.cpp" "%~dp0operations.cpp" "%~dp0ui.cpp" /link /SUBSYSTEM:WINDOWS /OUT:"%~2" /MANIFEST:EMBED /MANIFESTINPUT:"%~dp0app.manifest" user32.lib gdi32.lib ole32.lib shell32.lib uuid.lib comctl32.lib
exit /b %errorlevel%
