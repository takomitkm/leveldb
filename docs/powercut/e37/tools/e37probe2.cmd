@echo off
set PATH=D:\yzd\MSYS2\ucrt64\bin;D:\yzd\MSYS2\usr\bin;%PATH%
set TOOLS=D:\yzd\e34tools
set TREE=%TOOLS%\e37tree2
set WIMLIB=%TOOLS%\wimlib-1.14.4\wimlib-imagex.exe
if exist "%TREE%" (echo TREE2_EXISTS > D:\yzd\e37-probe2-build.log & exit /b 3)
if exist "D:\yzd\leveldb-e2e-yhPf93BW\pe-e37b.iso" (echo ISO_TARGET_EXISTS >> D:\yzd\e37-probe2-build.log & exit /b 4)
g++.exe -std=c++17 -O2 -static -o D:\yzd\e37probe2.exe D:\yzd\e37-probe2-src.cpp -lws2_32 > D:\yzd\e37-probe2-build.log 2>&1
echo PROBE_BUILD_EXIT=%ERRORLEVEL% >> D:\yzd\e37-probe2-build.log
findstr /c:"PROBE_BUILD_EXIT=0" D:\yzd\e37-probe2-build.log >nul || exit /b 5
mkdir "%TREE%\BOOT" "%TREE%\SOURCES"
copy /y "%TOOLS%\isoB34\BOOTMGR" "%TREE%\BOOTMGR" >nul
copy /y "%TOOLS%\isoB34\BCD" "%TREE%\BOOT\BCD" >nul
copy /y "%TOOLS%\isoB34\BOOT.SDI" "%TREE%\BOOT\BOOT.SDI" >nul
copy /y "%TOOLS%\etfsboot.com" "%TREE%\BOOT\ETFSBOOT.COM" >nul
copy /y "%TOOLS%\isoE34\boot.wim" "%TREE%\SOURCES\BOOT.WIM" >nul
"%WIMLIB%" info "%TREE%\SOURCES\BOOT.WIM" | findstr /b "Index:" > "%TOOLS%\e37idx2.txt"
for /f "tokens=2 delims=:" %%i in (%TOOLS%\e37idx2.txt) do (
  "%WIMLIB%" update "%TREE%\SOURCES\BOOT.WIM" %%i --command="add D:\yzd\e37probe2.exe /e13pe.exe" >> "%TOOLS%\e37iso2.log" 2>&1
  if errorlevel 1 (echo WIM_FAIL_%%i >> "%TOOLS%\e37iso2.log" & exit /b 3)
)
echo WIM_OK >> "%TOOLS%\e37iso2.log"
cd /d "%TREE%"
genisoimage -o D:\yzd\e37iso2.iso -b BOOT/ETFSBOOT.COM -no-emul-boot -boot-load-size 8 -c BOOT/BOOT.CATALOG -J -joliet-long -l -relaxed-filenames -iso-level 3 -d -N -V PETEST . >> "%TOOLS%\e37iso2.log" 2>&1
echo ISO_EXIT=%ERRORLEVEL% >> "%TOOLS%\e37iso2.log"
copy /y D:\yzd\e37iso2.iso D:\yzd\leveldb-e2e-yhPf93BW\pe-e37b.iso >nul
echo COPY_EXIT=%ERRORLEVEL% >> "%TOOLS%\e37iso2.log"
