@echo off
setlocal enabledelayedexpansion

set OUT=out_std
set DIST=dist

if exist "%OUT%" rmdir /s /q "%OUT%"
dist\bin\unholyc uhcstd %OUT%
if errorlevel 1 exit /b 1

rem Every generated .cc compiles on its own: includes are relative to each file.
rem Source basenames are unique across uhcstd, so object names do not collide.
mkdir "%OUT%\obj" 2>nul
for /r "%OUT%" %%f in (*.cc) do (
    c++ -std=c++17 -O2 -fno-exceptions -fno-rtti -c "%%f" -o "%OUT%\obj\%%~nf.o"
    if errorlevel 1 exit /b 1
)

mkdir "%DIST%\lib" 2>nul
if exist "%DIST%\lib\libuhc.a" del "%DIST%\lib\libuhc.a"
llvm-ar rcs "%DIST%\lib\libuhc.a" "%OUT%\obj\*.o"

rem Headers keep their tree: facades at the top, generated headers under uhc\ and __uhc\
if exist "%DIST%\include" rmdir /s /q "%DIST%\include"
xcopy "%OUT%\*.hh" "%DIST%\include\" /s /i /q >nul

rem UHC sources of the stdlib, for the language server
if exist "%DIST%\share\unholyc\src" rmdir /s /q "%DIST%\share\unholyc\src"
xcopy "uhcstd\*.uhh" "%DIST%\share\unholyc\src\" /s /i /q >nul
xcopy "uhcstd\*.uhc" "%DIST%\share\unholyc\src\" /s /i /q >nul

rmdir /s /q "%OUT%"
echo uhcstd -^> %DIST%
