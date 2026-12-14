@echo off
rem Build the AcuVoice NVDA add-on: the engine DLL for 32-bit and 64-bit
rem NVDA, then acuvoice-<version>.nvda-addon.
rem
rem Needs both MinGW-w64 toolchains. Defaults are the MSYS2 locations;
rem override them before running, for example:
rem   set MINGW32=C:\winlibs32\mingw32\bin
rem   set MINGW64=C:\winlibs64\mingw64\bin
rem The voice and dictionary data are taken from the "data" folder in the
rem root of the repository (data\Ulaw08Sb and data\Dictfls, see data\README.md).
setlocal
cd /d "%~dp0"
if not defined MINGW32 set MINGW32=C:\msys64\mingw32\bin
if not defined MINGW64 set MINGW64=C:\msys64\mingw64\bin
set ROOT=..
set DATA=%ROOT%\data
set STAGE=build\addon
set DRV=%STAGE%\synthDrivers\acuvoice
set SRC=dll\acuvoicedll.c %ROOT%\src\*.c
set FLAGS=-std=c89 -O2 -Wall -Wno-unused-label -Wno-unused-variable -Wno-tautological-compare -I%ROOT%\include -I%ROOT%\src -shared -static -static-libgcc -s
rem 32-bit: SSE2 doubles, so floating point matches the 64-bit build exactly
set FLAGS32=-msse2 -mfpmath=sse
set SNDFILES=hashsnds.ply hashfon1.cmp hashfon2.cmp hashfon3.cmp hashfon4.cmp
set DICTFILES=dict.fle hash.tab hash.dvl auxdict1.fle auxdict2.fle auxhash1.tab auxhash1.dvl auxhash2.tab auxhash2.dvl sufdict1.fle sufdict2.fle sufdict3.fle sufhash1.tab sufhash1.dvl sufhash2.tab sufhash2.dvl sufhash3.tab sufhash3.dvl userdict.fle userhash.tab userhash.dvl prtable.srt ptableex.srt tstamp.srt

if not exist "%MINGW32%\gcc.exe" (echo 32-bit gcc not found in %MINGW32% - set MINGW32. & goto :fail)
if not exist "%MINGW64%\gcc.exe" (echo 64-bit gcc not found in %MINGW64% - set MINGW64. & goto :fail)
where tar >nul 2>nul || (echo tar.exe not found [Windows 10 1803 or later has it]. & goto :fail)

echo Checking data...
for %%f in (%SNDFILES%) do if not exist "%DATA%\Ulaw08Sb\%%f" (echo Missing data\Ulaw08Sb\%%f & goto :fail)
for %%f in (%DICTFILES%) do if not exist "%DATA%\Dictfls\%%f" (echo Missing data\Dictfls\%%f & goto :fail)

echo Staging add-on files...
if exist build rmdir /s /q build
xcopy /e /i /q /y addon "%STAGE%" >nul || goto :fail
mkdir "%DRV%\lib\x86" "%DRV%\lib\x64" "%DRV%\data\Ulaw08Sb" "%DRV%\data\Dictfls" || goto :fail
for %%f in (%SNDFILES%) do copy /y "%DATA%\Ulaw08Sb\%%f" "%DRV%\data\Ulaw08Sb\" >nul || goto :fail
if exist "%DATA%\Ulaw08Sb\sndfmt.dat" copy /y "%DATA%\Ulaw08Sb\sndfmt.dat" "%DRV%\data\Ulaw08Sb\" >nul
for %%f in (%DICTFILES%) do copy /y "%DATA%\Dictfls\%%f" "%DRV%\data\Dictfls\" >nul || goto :fail

echo Building 32-bit engine (this takes a few minutes)...
set "OLDPATH=%PATH%"
set "PATH=%MINGW32%;%OLDPATH%"
"%MINGW32%\gcc.exe" %FLAGS% %FLAGS32% -o "%DRV%\lib\x86\acuvoice.dll" %SRC% -lm || goto :fail

echo Building 64-bit engine (this takes a few minutes)...
set "PATH=%MINGW64%;%OLDPATH%"
"%MINGW64%\gcc.exe" %FLAGS% -o "%DRV%\lib\x64\acuvoice.dll" %SRC% -lm || goto :fail

echo Packaging...
for /f "tokens=2 delims== " %%v in ('findstr /b "version" "addon\manifest.ini"') do set VERSION=%%v
set OUT=acuvoice-%VERSION%.nvda-addon
if exist "%OUT%" del "%OUT%"
if exist pkg.zip del pkg.zip
rem bsdtar writes a standard zip with forward-slash paths
tar -a -c -f pkg.zip -C "%STAGE%" manifest.ini synthDrivers doc || goto :fail
ren pkg.zip "%OUT%" || goto :fail
echo Built %OUT%
exit /b 0

:fail
echo Build failed.
exit /b 1
