@echo off
set PATH=D:\yzd\MSYS2\ucrt64\bin;D:\yzd\MSYS2\usr\bin;%PATH%
D:\yzd\MSYS2\usr\bin\bash.exe -lc "cd /d/yzd && if [ -e e37-src-prefix2 ]; then echo PREFIX2_EXISTS; exit 3; fi; mkdir e37-src-prefix2 && cd e37-src && tar -cf - --exclude=./build . | tar -xf - -C ../e37-src-prefix2 && cd .. && cp e37-prefix-env_windows.cc e37-src-prefix2/util/env_windows.cc && md5sum e37-src-prefix2/util/env_windows.cc e37-src-prefix2/util/env_windows_test.cc && echo VOLUMEROOTOF_COUNT=$(grep -c VolumeRootOf e37-src-prefix2/util/env_windows.cc) && ls e37-src-prefix2/cmake" > D:\yzd\e37-prefix2-tree.log 2>&1
if errorlevel 1 exit /b 3
cd /d D:\yzd\e37-src-prefix2
cmake.exe -S . -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Debug -DLEVELDB_BUILD_TESTS=ON -DLEVELDB_BUILD_BENCHMARKS=OFF > D:\yzd\e37-prefix2-cfg.log 2>&1
echo CFG_EXIT=%ERRORLEVEL% >> D:\yzd\e37-prefix2-cfg.log
cmake.exe --build build --target env_windows_test --parallel 8 > D:\yzd\e37-prefix2-build.log 2>&1
echo BUILD_EXIT=%ERRORLEVEL% >> D:\yzd\e37-prefix2-build.log
