@echo off
set PATH=D:\yzd\MSYS2\ucrt64\bin;D:\yzd\MSYS2\usr\bin;%PATH%
set LOG=D:\yzd\e37-probe5-build.log
if exist D:\yzd\e37probe5.exe (echo EXE5_EXISTS > %LOG% & exit /b 3)
cd /d D:\yzd\e37-src
g++.exe -std=c++17 -O2 -static -DE37_LINK_LEVELDB -ID:\yzd\e37-src\include -ID:\yzd\e37-src -o D:\yzd\e37probe5.exe D:\yzd\e37-probe5-src.cpp D:\yzd\e37-src\build\libleveldb.a -lws2_32 -lzstd -lsnappy > %LOG% 2>&1
echo PROBE5_BUILD_EXIT=%ERRORLEVEL% >> %LOG%
