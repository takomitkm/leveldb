@echo off
set PATH=D:\yzd\MSYS2\ucrt64\bin;D:\yzd\MSYS2\usr\bin;%PATH%
set OUT=D:\yzd\e37-envtest3.out
set CUR=C:\Users\YiZhidi\AppData\Local\Temp
set OLD=D:\yzd\e37-src-prefix2\build\env_windows_test.exe
if not exist "%CUR%\e37-tmp-cur-c" mkdir "%CUR%\e37-tmp-cur-c"
if not exist "%CUR%\e37-tmp-old-c" mkdir "%CUR%\e37-tmp-old-c"
if not exist "D:\yzd\e37-tmp-cur-d" mkdir "D:\yzd\e37-tmp-cur-d"
if not exist "D:\yzd\e37-tmp-old-d" mkdir "D:\yzd\e37-tmp-old-d"
echo ==== %DATE% %TIME% computer=%COMPUTERNAME% user=%USERNAME% ==== > %OUT%
whoami /user >> %OUT% 2>&1
whoami /groups | findstr /i "Mandatory" >> %OUT%
net localgroup Administrators >> %OUT% 2>&1
echo ==== rootopen probe (open only, no flush) ==== >> %OUT%
D:\yzd\e37-rootopen.exe C:\ D:\ >> %OUT% 2>&1
echo ==== GREEN current env_windows.cc (bd940b5), TEST_TMPDIR on C: ==== >> %OUT%
set TEST_TMPDIR=%CUR%\e37-tmp-cur-c
D:\yzd\e37-src\build\env_windows_test.exe --gtest_filter=EnvWindowsTest.ManifestSync* >> %OUT% 2>&1
echo EXIT=%ERRORLEVEL% >> %OUT%
echo ==== RED pre-fix env_windows.cc (41d8199), TEST_TMPDIR on C: ==== >> %OUT%
set TEST_TMPDIR=%CUR%\e37-tmp-old-c
%OLD% --gtest_filter=EnvWindowsTest.ManifestSync* >> %OUT% 2>&1
echo EXIT=%ERRORLEVEL% >> %OUT%
echo ==== pre-fix env_windows.cc (41d8199), TEST_TMPDIR on D: ==== >> %OUT%
set TEST_TMPDIR=D:\yzd\e37-tmp-old-d
%OLD% --gtest_filter=EnvWindowsTest.ManifestSync* >> %OUT% 2>&1
echo EXIT=%ERRORLEVEL% >> %OUT%
echo ==== current env_windows.cc (bd940b5), TEST_TMPDIR on D: ==== >> %OUT%
set TEST_TMPDIR=D:\yzd\e37-tmp-cur-d
D:\yzd\e37-src\build\env_windows_test.exe --gtest_filter=EnvWindowsTest.ManifestSync* >> %OUT% 2>&1
echo EXIT=%ERRORLEVEL% >> %OUT%
echo ALLDONE >> %OUT%
