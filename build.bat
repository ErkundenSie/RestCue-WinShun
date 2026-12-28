@echo off
setlocal EnableDelayedExpansion
cd /d "%~dp0"

set "OUTDIR=build\Release"
set "DISTDIR=dist\erkundensie.restcue"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"
if not exist "%OUTDIR%" exit /b 1

where cl >nul 2>nul
if not errorlevel 1 goto msvc

rem Auto-locate Visual Studio / Build Tools x64 environment
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        set "VSDIR=%%i"
    )
    if defined VSDIR if exist "!VSDIR!\VC\Auxiliary\Build\vcvars64.bat" (
        call "!VSDIR!\VC\Auxiliary\Build\vcvars64.bat" >nul
        where cl >nul 2>nul
        if not errorlevel 1 goto msvc
    )
)

where g++ >nul 2>nul
if not errorlevel 1 goto mingw
where zig >nul 2>nul
if not errorlevel 1 goto zig

echo No C++ compiler found. Install Visual Studio Build Tools (C++), MinGW-w64, or Zig.
exit /b 1

:msvc
rc /nologo /I src /fo%OUTDIR%\restcue_plugin.res src\restcue_plugin.rc
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /O2 /W4 /permissive- /utf-8 /MT /I src /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 src\main.cpp %OUTDIR%\restcue_plugin.res /Fo%OUTDIR%\main.obj /Fe%OUTDIR%\RestCuePlugin.exe /link /MANIFEST:NO /SUBSYSTEM:CONSOLE user32.lib gdi32.lib gdiplus.lib d2d1.lib dwrite.lib comctl32.lib dwmapi.lib psapi.lib
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /permissive- /utf-8 /MT /I src tests\timer_tests.cpp /Fo%OUTDIR%\timer_tests.obj /Fe%OUTDIR%\timer_tests.exe
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /permissive- /utf-8 /MT /I src /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 tests\overlay_tests.cpp /Fo%OUTDIR%\overlay_tests.obj /Fe%OUTDIR%\overlay_tests.exe /link gdiplus.lib d2d1.lib dwrite.lib gdi32.lib user32.lib
if errorlevel 1 exit /b 1
cl /nologo /std:c++17 /EHsc /W4 /permissive- /utf-8 /MT /I src /DUNICODE /D_UNICODE /D_WIN32_WINNT=0x0A00 tests\protocol_tests.cpp /Fo%OUTDIR%\protocol_tests.obj /Fe%OUTDIR%\protocol_tests.exe
if errorlevel 1 exit /b 1
goto test

:mingw
windres -I src src\restcue_plugin.rc -O coff -o %OUTDIR%\restcue_plugin_res.o
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -I src -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -static src\main.cpp %OUTDIR%\restcue_plugin_res.o -o %OUTDIR%\RestCuePlugin.exe -luser32 -lgdi32 -lgdiplus -ld2d1 -ldwrite -lcomctl32 -ldwmapi -lpsapi
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -Wall -Wextra -I src -static tests\timer_tests.cpp -o %OUTDIR%\timer_tests.exe
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -Wall -Wextra -I src -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -static tests\overlay_tests.cpp -o %OUTDIR%\overlay_tests.exe -lgdiplus -ld2d1 -ldwrite -lgdi32 -luser32
if errorlevel 1 exit /b 1
g++ -std=c++17 -O2 -Wall -Wextra -I src -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -static tests\protocol_tests.cpp -o %OUTDIR%\protocol_tests.exe
if errorlevel 1 exit /b 1
goto test

:zig
zig rc /I src /fo %OUTDIR%\restcue_plugin.res src\restcue_plugin.rc
if errorlevel 1 exit /b 1
zig c++ -std=c++17 -O2 -Wall -Wextra -Wpedantic -I src -DUNICODE -D_UNICODE -U_WIN32_WINNT -D_WIN32_WINNT=0x0A00 -target x86_64-windows-gnu -static src\main.cpp %OUTDIR%\restcue_plugin.res -o %OUTDIR%\RestCuePlugin.exe -luser32 -lgdi32 -lgdiplus -ld2d1 -ldwrite -lcomctl32 -ldwmapi -lpsapi
if errorlevel 1 exit /b 1
zig c++ -std=c++17 -O2 -Wall -Wextra -I src -target x86_64-windows-gnu -static tests\timer_tests.cpp -o %OUTDIR%\timer_tests.exe
if errorlevel 1 exit /b 1
zig c++ -std=c++17 -O2 -Wall -Wextra -I src -DUNICODE -D_UNICODE -U_WIN32_WINNT -D_WIN32_WINNT=0x0A00 -target x86_64-windows-gnu -static tests\overlay_tests.cpp -o %OUTDIR%\overlay_tests.exe -lgdiplus -ld2d1 -ldwrite -lgdi32 -luser32
if errorlevel 1 exit /b 1
zig c++ -std=c++17 -O2 -Wall -Wextra -I src -DUNICODE -D_UNICODE -U_WIN32_WINNT -D_WIN32_WINNT=0x0A00 -target x86_64-windows-gnu -static tests\protocol_tests.cpp -o %OUTDIR%\protocol_tests.exe
if errorlevel 1 exit /b 1

:test
echo.
echo [1/3] Running timer_tests...
%OUTDIR%\timer_tests.exe
if errorlevel 1 exit /b 1
echo [2/3] Running overlay_tests...
%OUTDIR%\overlay_tests.exe
if errorlevel 1 exit /b 1
echo [3/3] Running protocol_tests...
%OUTDIR%\protocol_tests.exe %OUTDIR%\RestCuePlugin.exe
if errorlevel 1 exit /b 1

rem Package clean installable WinShun plugin folder
if exist "%DISTDIR%" rmdir /s /q "%DISTDIR%"
mkdir "%DISTDIR%"
copy /y "plugin.json" "%DISTDIR%\plugin.json" >nul
copy /y "%OUTDIR%\RestCuePlugin.exe" "%DISTDIR%\RestCuePlugin.exe" >nul
copy /y "assets\restcue.png" "%DISTDIR%\icon.png" >nul
copy /y "README.md" "%DISTDIR%\README.md" >nul
if exist "LICENSE" copy /y "LICENSE" "%DISTDIR%\LICENSE" >nul

echo.
echo Built plugin package: %CD%\%DISTDIR%
dir /b "%DISTDIR%"
