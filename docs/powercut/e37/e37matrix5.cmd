@echo off
set PATH=D:\yzd\MSYS2\ucrt64\bin;D:\yzd\MSYS2\usr\bin;%PATH%
cd /d D:\yzd\leveldb-e2e-yhPf93BW
D:\yzd\MSYS2\usr\bin\bash.exe -lc "cd /d/yzd/leveldb-e2e-yhPf93BW && bash ./e37-matrix5.sh" > D:\yzd\e37-matrix5.log 2>&1
echo MATRIX5_EXIT=%ERRORLEVEL% >> D:\yzd\e37-matrix5.log
