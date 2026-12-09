@echo off
setlocal
title Flatline Release Build
cd /d "%~dp0"
where cmake >nul 2>nul || (
  echo ERROR: CMake was not found.
  echo Install CMake support through Visual Studio Installer, then try again.
  goto :failed
)
echo Configuring Flatline for Visual Studio 2026 x64...
cmake --preset vs2026-x64
if errorlevel 1 goto :configure_failed

echo.
echo Building Flatline Release...
cmake --build --preset release
if errorlevel 1 goto :failed

echo.
echo Running unit tests...
ctest --preset release
if errorlevel 1 goto :tests_failed

echo.
echo SUCCESS
echo Executable: %~dp0build-vs2026\Release\Flatline.exe
echo.
pause
exit /b 0

:configure_failed
echo.
echo ERROR: CMake could not configure the Visual Studio 2026 build.
echo Open Visual Studio Installer, select Modify, and make sure
echo "Desktop development with C++" and CMake tools are installed.
goto :failed

:tests_failed
echo.
echo ERROR: The program built, but one or more unit tests failed.

:failed
echo.
echo The build did not complete. This window will remain open so the error can be copied.
echo.
pause
exit /b 1
