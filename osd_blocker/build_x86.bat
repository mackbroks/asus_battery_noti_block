@echo off
setlocal enabledelayedexpansion

set "ROOT=%~dp0.."
set "OUT=%ROOT%\build"
set "MINHOOK=%ROOT%\third_party\minhook"

if not exist "%MINHOOK%\include\MinHook.h" (
    echo Fetching MinHook into "%MINHOOK%"...
    if not exist "%ROOT%\third_party" mkdir "%ROOT%\third_party"
    git clone --depth 1 https://github.com/TsudaKageyu/minhook.git "%MINHOOK%"
    if errorlevel 1 (
        echo ERROR: Failed to clone MinHook. Install git or place MinHook at third_party\minhook.
        exit /b 1
    )
)

if not exist "%OUT%" mkdir "%OUT%"

set "VCVARS="
if exist "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars32.bat"
) else if exist "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat" (
    set "VCVARS=C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars32.bat"
)

if "%VCVARS%"=="" (
    echo ERROR: Could not locate VS2022 vcvars32.bat
    exit /b 1
)

call "%VCVARS%"
if errorlevel 1 exit /b 1

echo.
echo [1/2] Building osd_hook.dll (x86)...
cl /nologo /O2 /W4 /EHsc /MT /DUNICODE /D_UNICODE /LD ^
    /I"%MINHOOK%\include" ^
    "%~dp0osd_hook.cpp" ^
    "%MINHOOK%\src\buffer.c" ^
    "%MINHOOK%\src\hook.c" ^
    "%MINHOOK%\src\trampoline.c" ^
    "%MINHOOK%\src\hde\hde32.c" ^
    /Fe:"%OUT%\osd_hook.dll" ^
    /Fo:"%OUT%\\" ^
    /link user32.lib gdi32.lib
if errorlevel 1 exit /b 1

echo.
echo [2/3] Building osd_loader.exe (x86 console)...
cl /nologo /O2 /W4 /EHsc /MT /DUNICODE /D_UNICODE ^
    "%~dp0osd_loader.cpp" ^
    /Fe:"%OUT%\osd_loader.exe" ^
    /Fo:"%OUT%\\" ^
    /link user32.lib advapi32.lib
if errorlevel 1 exit /b 1

echo.
echo [3/3] Building osd_loader_bg.exe (x86 windowless background loader)...
cl /nologo /O2 /W4 /EHsc /MT /DUNICODE /D_UNICODE ^
    "%~dp0osd_loader.cpp" ^
    /Fe:"%OUT%\osd_loader_bg.exe" ^
    /Fo:"%OUT%\\" ^
    /link /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup user32.lib advapi32.lib
if errorlevel 1 exit /b 1

copy /Y "%~dp0osd_hashes.txt" "%OUT%\osd_hashes.txt" >nul

echo.
echo Build succeeded:
echo   %OUT%\osd_hook.dll
echo   %OUT%\osd_loader.exe
echo   %OUT%\osd_loader_bg.exe
echo   %OUT%\osd_hashes.txt
endlocal
