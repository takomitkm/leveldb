# Copyright 2017 The LevelDB Authors. All rights reserved.
# Use of this source code is governed by a BSD-style license that can be
# found in the LICENSE file. See the AUTHORS file for names of contributors.

cmake_minimum_required(VERSION 3.22)
# Keep the version below in sync with the one in db.h
project(leveldb VERSION 1.23.0 LANGUAGES C CXX)

# C standard can be overridden when this is used as a sub-project.
if(NOT CMAKE_C_STANDARD)
  # This project can use C11, but will gracefully decay down to C89.
  set(CMAKE_C_STANDARD 11)
  set(CMAKE_C_STANDARD_REQUIRED OFF)
  set(CMAKE_C_EXTENSIONS OFF)
endif(NOT CMAKE_C_STANDARD)

# C++ standard can be overridden when this is used as a sub-project.
if(NOT CMAKE_CXX_STANDARD)
  # This project requires C++17.
  set(CMAKE_CXX_STANDARD 17)
  set(CMAKE_CXX_STANDARD_REQUIRED ON)
  set(CMAKE_CXX_EXTENSIONS OFF)
endif(NOT CMAKE_CXX_STANDARD)

if (WIN32)
  set(LEVELDB_PLATFORM_NAME LEVELDB_PLATFORM_WINDOWS)
  # TODO(cmumford): Make UNICODE configurable for Windows.
  add_definitions(-D_UNICODE -DUNICODE)
else (WIN32)
  set(LEVELDB_PLATFORM_NAME LEVELDB_PLATFORM_POSIX)
endif (WIN32)


# A failed check_* writes an EMPTY cache entry, and CMake treats "entry
# present" as "already answered" -- the probe then never re-runs, so a stale
# empty result silently sticks forever (e.g. db_bench_tree_db stayed skipped
# after the kyotocabinet probe was fixed). Drop empty cache entries right
# before probing: every configure then re-detects, while non-empty values (a
# successful run, or an explicit -DHAVE_*=... pin from the command line) are
# kept.
function(leveldb_drop_stale_probe_cache var)
  if(DEFINED CACHE{${var}} AND "${${var}}" STREQUAL "")
    unset(${var} CACHE)
  endif()
endfunction()
option(LEVELDB_BUILD_TESTS "Build LevelDB's unit tests" ON)
option(LEVELDB_BUILD_BENCHMARKS "Build LevelDB's benchmarks" ON)
option(LEVELDB_INSTALL "Install LevelDB's header and library" ON)
option(LEVELDB_DISABLE_EXCEPTIONS "Build LevelDB without C++ exceptions" OFF)
option(LEVELDB_DISABLE_RTTI "Disable Rtti" OFF)
option(LEVELDB_WINDOWS_UTF8_PATHS "Interpret Windows paths as UTF-8 instead of the file API code page" ON)

include(CheckIncludeFile)
leveldb_drop_stale_probe_cache(HAVE_UNISTD_H)
check_include_file("unistd.h" HAVE_UNISTD_H)

include(CheckLibraryExists)
# Each can be overridden on the command line (-DHAVE_CRC32C=OFF, ...).
# By default check_library_exists() links a probe executable against the
# library; some cross toolchains skip that link step (for example with
# CMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY), after which a missing
# library can still probe as found — set the HAVE_* variables explicitly
# in cross builds.
leveldb_drop_stale_probe_cache(HAVE_CRC32C)
check_library_exists(crc32c crc32c_value "" HAVE_CRC32C)
leveldb_drop_stale_probe_cache(HAVE_SNAPPY)
check_library_exists(snappy snappy_compress "" HAVE_SNAPPY)
# The exported symbol is ZSTD_compress (capital), not zstd_compress:
# a lowercase probe never links, so HAVE_ZSTD stayed empty even with
# libzstd-dev installed and the zstd compression path was never compiled.
leveldb_drop_stale_probe_cache(HAVE_ZSTD)
check_library_exists(zstd ZSTD_compress "" HAVE_ZSTD)
leveldb_drop_stale_probe_cache(HAVE_TCMALLOC)
check_library_exists(tcmalloc malloc "" HAVE_TCMALLOC)

include(CheckCXXSymbolExists)
# Using check_cxx_symbol_exists() instead of check_c_symbol_exists() because
# we're including the header from C++, and feature detection should use the same
# compiler language that the project will use later. Principles aside, some
# versions of do not expose fdatasync() in <unistd.h> in standard C mode
# (-std=c11), but do expose the function in standard C++ mode (-std=c++11).
leveldb_drop_stale_probe_cache(HAVE_FDATASYNC)
check_cxx_symbol_exists(fdatasync "unistd.h" HAVE_FDATASYNC)
leveldb_drop_stale_probe_cache(HAVE_FULLFSYNC)
check_cxx_symbol_exists(F_FULLFSYNC "fcntl.h" HAVE_FULLFSYNC)
leveldb_drop_stale_probe_cache(HAVE_O_CLOEXEC)
check_cxx_symbol_exists(O_CLOEXEC "fcntl.h" HAVE_O_CLOEXEC)

# Compiler flags (-fno-exceptions/-fno-rtti//EHs-c-/GR-) are applied to
# leveldb's own targets only, not directory-wide: add_compile_options() here
# would also hit benchmarks like db_bench_tree_db, whose system headers
# (Kyoto Cabinet) need exception handling.
# Exceptions stay on by default so the library matches how consumers build
# against the public headers (their STL is compiled with _HAS_EXCEPTIONS=1);
# -DLEVELDB_DISABLE_EXCEPTIONS=ON opts out for codebases that disable
# exceptions project-wide. On MSVC that also sets _HAS_EXCEPTIONS=0, and that
# definition has to be directory-wide rather than target-scoped: the STL
# headers are inlined into every TU in this directory, so a library built with
# 0 next to tests/benchmarks built with 1 would give the same inline functions
# two different definitions (ODR violation, linker picks one arbitrarily).
# Directory properties do not propagate upwards, so add_subdirectory()
# consumers are still left alone.
set(LEV_EL_NO_EH "")
set(LEV_EL_NO_RTTI "")
if(LEVELDB_DISABLE_EXCEPTIONS)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Disable C++ exceptions. The STL macro is directory-wide on purpose; see
    # the note above about ODR.
    set(LEV_EL_NO_EH /EHs-c-)
    add_compile_definitions(_HAS_EXCEPTIONS=0)
  else(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Disable C++ exceptions.
    set(LEV_EL_NO_EH -fno-exceptions)
  endif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
endif(LEVELDB_DISABLE_EXCEPTIONS)
if(LEVELDB_DISABLE_RTTI)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Disable RTTI.
    set(LEV_EL_NO_RTTI /GR-)
  else(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    # Disable RTTI.
    set(LEV_EL_NO_RTTI -fno-rtti)
  endif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
endif(LEVELDB_DISABLE_RTTI)

if(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  # Enable strict prototype warnings for C code in clang and gcc.
  if(NOT CMAKE_C_FLAGS MATCHES "-Wstrict-prototypes")
    set(CMAKE_C_FLAGS "${CMAKE_C_FLAGS} -Wstrict-prototypes")
  endif(NOT CMAKE_C_FLAGS MATCHES "-Wstrict-prototypes")
endif(NOT CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")

# Test whether -Wthread-safety is available. See
# https://clang.llvm.org/docs/ThreadSafetyAnalysis.html
include(CheckCXXCompilerFlag)
leveldb_drop_stale_probe_cache(HAVE_CLANG_THREAD_SAFETY)
check_cxx_compiler_flag(-Wthread-safety HAVE_CLANG_THREAD_SAFETY)

# Used by googletest.
leveldb_drop_stale_probe_cache(LEVELDB_HAVE_NO_MISSING_FIELD_INITIALIZERS)
check_cxx_compiler_flag(-Wno-missing-field-initializers
                        LEVELDB_HAVE_NO_MISSING_FIELD_INITIALIZERS)

include(CheckCXXSourceCompiles)

# Test whether C++17 __has_include is available.
leveldb_drop_stale_probe_cache(HAVE_CXX17_HAS_INCLUDE)
check_cxx_source_compiles("
#if defined(__has_include) &&  __has_include(<string>)
#include <string>
#endif
int main() { std::string str; return 0; }
" HAVE_CXX17_HAS_INCLUDE)

set(LEVELDB_PUBLIC_INCLUDE_DIR "include/leveldb")
set(LEVELDB_PORT_CONFIG_DIR "include/port")

configure_file(
  "port/port_config.h.in"
  "${PROJECT_BINARY_DIR}/${LEVELDB_PORT_CONFIG_DIR}/port_config.h"
)

include_directories(
  "${PROJECT_BINARY_DIR}/include"
  "."
)

if(BUILD_SHARED_LIBS)
  # Only export LEVELDB_EXPORT symbols from the shared library.
  add_compile_options(-fvisibility=hidden)
endif(BUILD_SHARED_LIBS)

# Must be included before CMAKE_INSTALL_INCLUDEDIR is used.
include(GNUInstallDirs)

add_library(leveldb "")
# leveldb honors the LEVELDB_DISABLE_* options above; other targets in this
# directory (benchmarks, tests) keep the compiler defaults. When set,
# _HAS_EXCEPTIONS is a directory-level definition for ODR reasons; see the
# note near the options at the top.
target_compile_options(leveldb PRIVATE ${LEV_EL_NO_EH} ${LEV_EL_NO_RTTI})
target_sources(leveldb
  PRIVATE
    "${PROJECT_BINARY_DIR}/${LEVELDB_PORT_CONFIG_DIR}/port_config.h"
    "db/builder.cc"
    "db/builder.h"
    "db/c.cc"
    "db/db_impl.cc"
    "db/db_impl.h"
    "db/db_iter.cc"
    "db/db_iter.h"
    "db/dbformat.cc"
    "db/dbformat.h"
    "db/dumpfile.cc"
    "db/filename.cc"
    "db/filename.h"
    "db/log_format.h"
    "db/log_reader.cc"
    "db/log_reader.h"
    "db/log_writer.cc"
    "db/log_writer.h"
    "db/memtable.cc"
    "db/memtable.h"
    "db/repair.cc"
    "db/skiplist.h"
    "db/snapshot.h"
    "db/table_cache.cc"
    "db/table_cache.h"
    "db/version_edit.cc"
    "db/version_edit.h"
    "db/version_set.cc"
    "db/version_set.h"
    "db/write_batch_internal.h"
    "db/write_batch.cc"
    "port/port_stdcxx.h"
    "port/port.h"
    "port/thread_annotations.h"
    "table/block_builder.cc"
    "table/block_builder.h"
    "table/block.cc"
    "table/block.h"
    "table/filter_block.cc"
    "table/filter_block.h"
    "table/format.cc"
    "table/format.h"
    "table/iterator_wrapper.h"
    "table/iterator.cc"
    "table/merger.cc"
    "table/merger.h"
    "table/table_builder.cc"
    "table/table.cc"
    "table/two_level_iterator.cc"
    "table/two_level_iterator.h"
    "util/arena.cc"
    "util/arena.h"
    "util/bloom.cc"
    "util/cache.cc"
    "util/coding.cc"
    "util/coding.h"
    "util/comparator.cc"
    "util/crc32c.cc"
    "util/crc32c.h"
    "util/env.cc"
    "util/env_test_hooks.cc"
    "util/env_test_hooks.h"
    "util/filter_policy.cc"
    "util/fs_order_leveldb_env.cc"
    "util/fs_order_workload.cc"
    "util/fs_order_workload.h"
    "util/hash.cc"
    "util/hash.h"
    "util/logging.cc"
    "util/logging.h"
    "util/mutexlock.h"
    "util/no_destructor.h"
    "util/options.cc"
    "util/random.h"
    "util/status.cc"

  # Only CMake 3.3+ supports PUBLIC sources in targets exported by "install".
  $<$<VERSION_GREATER:CMAKE_VERSION,3.2>:PUBLIC>
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/c.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/cache.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/comparator.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/db.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/dumpfile.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/env.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/export.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/filter_policy.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/iterator.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/options.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/slice.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/status.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/table_builder.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/table.h"
    "${LEVELDB_PUBLIC_INCLUDE_DIR}/write_batch.h"
)

if (WIN32)
  target_compile_definitions(leveldb PRIVATE
    LEVELDB_WINDOWS_UTF8_PATHS=$<BOOL:${LEVELDB_WINDOWS_UTF8_PATHS}>)
  target_sources(leveldb
    PRIVATE
      "util/env_windows.cc"
      "util/fs_order_windows.cc"
      "util/windows_logger.h"
  )
else (WIN32)
  target_sources(leveldb
    PRIVATE
      "util/env_posix.cc"
      "util/fs_order_posix.cc"
      "util/posix_logger.h"
  )
endif (WIN32)

# MemEnv is not part of the interface and could be pulled to a separate library.
target_sources(leveldb
  PRIVATE
    "helpers/memenv/memenv.cc"
    "helpers/memenv/memenv.h"
)

target_include_directories(leveldb
  PUBLIC
    $<BUILD_INTERFACE:${PROJECT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)

set_target_properties(leveldb
  PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR})

target_compile_definitions(leveldb
  PRIVATE
    # Used by include/export.h when building shared libraries.
    LEVELDB_COMPILE_LIBRARY
    # Used by port/port.h.
    ${LEVELDB_PLATFORM_NAME}=1
)
if (NOT HAVE_CXX17_HAS_INCLUDE)
  target_compile_definitions(leveldb
    PRIVATE
      LEVELDB_HAS_PORT_CONFIG_H=1
  )
endif(NOT HAVE_CXX17_HAS_INCLUDE)

if(BUILD_SHARED_LIBS)
  target_compile_definitions(leveldb
    PUBLIC
      # Used by include/export.h.
      LEVELDB_SHARED_LIBRARY
  )
endif(BUILD_SHARED_LIBS)

if(HAVE_CLANG_THREAD_SAFETY)
  target_compile_options(leveldb
    PUBLIC
      -Werror -Wthread-safety)
endif(HAVE_CLANG_THREAD_SAFETY)

if (WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
  target_compile_options(leveldb
    PUBLIC
      -Wno-deprecated-declarations)
endif(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")

if(HAVE_CRC32C)
  target_link_libraries(leveldb crc32c)
endif(HAVE_CRC32C)
if(HAVE_SNAPPY)
  target_link_libraries(leveldb snappy)
endif(HAVE_SNAPPY)
if(HAVE_ZSTD)
  target_link_libraries(leveldb zstd)
endif(HAVE_ZSTD)
if(HAVE_TCMALLOC)
  target_link_libraries(leveldb tcmalloc)
endif(HAVE_TCMALLOC)

# Needed by port_stdcxx.h
find_package(Threads REQUIRED)
target_link_libraries(leveldb Threads::Threads)

add_executable(leveldbutil
  "db/leveldbutil.cc"
)
target_link_libraries(leveldbutil leveldb)

if(LEVELDB_BUILD_TESTS)
  enable_testing()

  # Prevent overriding the parent project's compiler/linker settings on Windows.
  set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
  # GoogleTest uses an uppercase install option for both gtest and gmock.
  set(INSTALL_GTEST OFF CACHE BOOL "Do not install private test dependencies" FORCE)
  set(build_gmock ON)

  # Test dependencies stay private and static even when LevelDB is a DLL.
  # In particular, test executables must not require gtest DLLs from another
  # build directory at startup.
  function(leveldb_test_dependencies)
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POLICY_DEFAULT_CMP0077 NEW)
    add_subdirectory("third_party/googletest")
  endfunction()
  leveldb_test_dependencies()

  # GoogleTest triggers a missing field initializers warning.
  if(LEVELDB_HAVE_NO_MISSING_FIELD_INITIALIZERS)
    set_property(TARGET gtest
        APPEND PROPERTY COMPILE_OPTIONS -Wno-missing-field-initializers)
    set_property(TARGET gmock
        APPEND PROPERTY COMPILE_OPTIONS -Wno-missing-field-initializers)
  endif(LEVELDB_HAVE_NO_MISSING_FIELD_INITIALIZERS)

  add_executable(leveldb_tests "")
  target_sources(leveldb_tests
    PRIVATE
      # "db/fault_injection_test.cc"
      # "issues/issue178_test.cc"
      # "issues/issue200_test.cc"
      # "issues/issue320_test.cc"
      "${PROJECT_BINARY_DIR}/${LEVELDB_PORT_CONFIG_DIR}/port_config.h"
      # "util/env_test.cc"
      "util/status_test.cc"
      "util/no_destructor_test.cc"
      "util/testutil.cc"
      "util/testutil.h"
  )
  if(NOT BUILD_SHARED_LIBS)
    target_sources(leveldb_tests
      PRIVATE
        "db/autocompact_test.cc"
        "db/builder_test.cc"
        "db/corruption_test.cc"
        "db/db_test.cc"
        "db/dbformat_test.cc"
        "db/filename_test.cc"
        "db/log_test.cc"
        "db/recovery_test.cc"
        "db/skiplist_test.cc"
        "db/version_edit_test.cc"
        "db/version_set_test.cc"
        "db/write_batch_test.cc"
        "helpers/memenv/memenv_test.cc"
        "table/filter_block_test.cc"
        "table/format_1349_test.cc"
        "table/table_test.cc"
        "util/arena_test.cc"
        "util/bloom_test.cc"
        "util/cache_test.cc"
        "util/coding_test.cc"
        "util/crc32c_test.cc"
        "util/hash_test.cc"
        "util/logging_test.cc"
    )
  endif(NOT BUILD_SHARED_LIBS)
  target_link_libraries(leveldb_tests leveldb gmock gtest gtest_main)
  target_compile_definitions(leveldb_tests
    PRIVATE
      ${LEVELDB_PLATFORM_NAME}=1
  )
  if (NOT HAVE_CXX17_HAS_INCLUDE)
    target_compile_definitions(leveldb_tests
      PRIVATE
        LEVELDB_HAS_PORT_CONFIG_H=1
    )
  endif(NOT HAVE_CXX17_HAS_INCLUDE)

  add_test(NAME "leveldb_tests" COMMAND "leveldb_tests")

  function(leveldb_test test_file)
    get_filename_component(test_target_name "${test_file}" NAME_WE)

    add_executable("${test_target_name}" "")
    target_sources("${test_target_name}"
      PRIVATE
        "${PROJECT_BINARY_DIR}/${LEVELDB_PORT_CONFIG_DIR}/port_config.h"
        "util/testutil.cc"
        "util/testutil.h"

        "${test_file}"
    )
    target_link_libraries("${test_target_name}" leveldb gmock gtest)
    target_compile_definitions("${test_target_name}"
      PRIVATE
        ${LEVELDB_PLATFORM_NAME}=1
    )
    if (NOT HAVE_CXX17_HAS_INCLUDE)
      target_compile_definitions("${test_target_name}"
        PRIVATE
          LEVELDB_HAS_PORT_CONFIG_H=1
      )
    endif(NOT HAVE_CXX17_HAS_INCLUDE)

    add_test(NAME "${test_target_name}" COMMAND "${test_target_name}")
  endfunction(leveldb_test)

  leveldb_test("db/c_test.c")
  if(WIN32)
    leveldb_test("util/windows_path_test.cc")
    target_compile_definitions(windows_path_test PRIVATE
      LEVELDB_WINDOWS_UTF8_PATHS=$<BOOL:${LEVELDB_WINDOWS_UTF8_PATHS}>)
  endif(WIN32)

  # The fs_order workload symbols are internal to the static leveldb library
  # (not LEVELDB_EXPORT), so these tests build only against the static library,
  # alongside the env_{posix,windows}_tests that share the same constraint.
  if(NOT BUILD_SHARED_LIBS)
    # Portable fs-order workload and verifier tests.  These run on every
    # platform and through the real leveldb::Env where the workload can be
    # expressed with Env primitives.
    leveldb_test("util/fs_order_test.cc")
    if(WIN32)
      leveldb_test("util/fs_order_windows_test.cc")
    else(WIN32)
      leveldb_test("util/fs_order_posix_test.cc")
    endif(WIN32)

    # TODO(costan): This test also uses
    #               "util/env_{posix|windows}_test_helper.h"
    if (WIN32)
      leveldb_test("util/env_windows_test.cc")
    else (WIN32)
      leveldb_test("util/env_posix_test.cc")
      if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        # Inject short reads and errors without allocating multi-gigabyte blocks.
        target_compile_definitions(env_posix_test PRIVATE LEVELDB_TEST_PREAD_WRAP=1)
        target_link_options(env_posix_test PRIVATE "-Wl,--wrap=pread")
      endif()
    endif (WIN32)
  endif(NOT BUILD_SHARED_LIBS)
endif(LEVELDB_BUILD_TESTS)

option(LEVELDB_BUILD_FUZZ_TESTS "Build LevelDB's fuzz harnesses" OFF)
if(LEVELDB_BUILD_FUZZ_TESTS)
  add_executable(leveldb_fuzz_db "")
  target_sources(leveldb_fuzz_db
    PRIVATE
      "${PROJECT_SOURCE_DIR}/fuzz/fuzz_db.cc"
  )
  target_link_libraries(leveldb_fuzz_db leveldb)
  add_executable(leveldb_fuzz_recovery "")
  target_sources(leveldb_fuzz_recovery
    PRIVATE
      "${PROJECT_SOURCE_DIR}/fuzz/fuzz_recovery.cc"
  )
  target_link_libraries(leveldb_fuzz_recovery leveldb)
endif(LEVELDB_BUILD_FUZZ_TESTS)

if(LEVELDB_BUILD_BENCHMARKS)
  # This project uses Google benchmark for benchmarking.
  set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
  set(BENCHMARK_ENABLE_EXCEPTIONS OFF CACHE BOOL "" FORCE)
  add_subdirectory("third_party/benchmark")
  if (WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(benchmark
      PUBLIC
    -Wno-invalid-offsetof -Wno-shorten-64-to-32)
  endif(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")

  function(leveldb_benchmark bench_file)
    get_filename_component(bench_target_name "${bench_file}" NAME_WE)

    add_executable("${bench_target_name}" "")
    target_sources("${bench_target_name}"
      PRIVATE
        "${PROJECT_BINARY_DIR}/${LEVELDB_PORT_CONFIG_DIR}/port_config.h"
        "util/histogram.cc"
        "util/histogram.h"
        "util/testutil.cc"
        "util/testutil.h"

        "${bench_file}"
    )
    target_link_libraries("${bench_target_name}" leveldb gmock gtest benchmark)
    target_compile_definitions("${bench_target_name}"
      PRIVATE
        ${LEVELDB_PLATFORM_NAME}=1
    )
    if (NOT HAVE_CXX17_HAS_INCLUDE)
      target_compile_definitions("${bench_target_name}"
        PRIVATE
          LEVELDB_HAS_PORT_CONFIG_H=1
      )
    endif(NOT HAVE_CXX17_HAS_INCLUDE)
  endfunction(leveldb_benchmark)

  if(NOT BUILD_SHARED_LIBS)
    leveldb_benchmark("benchmarks/db_bench.cc")
  endif(NOT BUILD_SHARED_LIBS)

  leveldb_drop_stale_probe_cache(HAVE_SQLITE3)
  check_library_exists(sqlite3 sqlite3_open "" HAVE_SQLITE3)
  if(HAVE_SQLITE3)
    leveldb_benchmark("benchmarks/db_bench_sqlite3.cc")
    target_link_libraries(db_bench_sqlite3 sqlite3)
  endif(HAVE_SQLITE3)

  # check_library_exists is insufficient here because the library names have
  # different manglings when compiled with clang or gcc, at least when installed
  # with Homebrew on Mac.
  set(OLD_CMAKE_REQURED_LIBRARIES ${CMAKE_REQUIRED_LIBRARIES})
  list(APPEND CMAKE_REQUIRED_LIBRARIES kyotocabinet)
  # Kyoto Cabinet's headers use exceptions, so probe with them re-enabled:
  # a -fno-exceptions in CMAKE_CXX_FLAGS would otherwise fail this check for
  # the wrong reason and db_bench_tree_db would silently disappear.
  set(OLD_CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS}")
  if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} /EHsc")
  else(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    set(CMAKE_REQUIRED_FLAGS "${CMAKE_REQUIRED_FLAGS} -fexceptions")
  endif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  leveldb_drop_stale_probe_cache(HAVE_KYOTOCABINET)
  check_cxx_source_compiles("
#include <kcpolydb.h>

int main() {
  kyotocabinet::TreeDB* db = new kyotocabinet::TreeDB();
  delete db;
  return 0;
}
  "  HAVE_KYOTOCABINET)
  set(CMAKE_REQUIRED_FLAGS "${OLD_CMAKE_REQUIRED_FLAGS}")
  set(CMAKE_REQUIRED_LIBRARIES ${OLD_CMAKE_REQURED_LIBRARIES})
  if(HAVE_KYOTOCABINET)
    leveldb_benchmark("benchmarks/db_bench_tree_db.cc")
    target_link_libraries(db_bench_tree_db kyotocabinet)
    # Same reason as the probe above: this benchmark cannot compile without
    # exception handling, whatever the surrounding project decides.
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
      target_compile_options(db_bench_tree_db PRIVATE /EHsc)
    else(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
      target_compile_options(db_bench_tree_db PRIVATE -fexceptions)
    endif(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
  endif(HAVE_KYOTOCABINET)
endif(LEVELDB_BUILD_BENCHMARKS)

if(LEVELDB_INSTALL)
  install(TARGETS leveldb
    EXPORT leveldbTargets
    RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
    LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
    ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  )
  install(
    FILES
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/c.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/cache.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/comparator.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/db.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/dumpfile.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/env.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/export.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/filter_policy.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/iterator.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/options.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/slice.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/status.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/table_builder.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/table.h"
      "${LEVELDB_PUBLIC_INCLUDE_DIR}/write_batch.h"
    DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/leveldb"
  )

  include(CMakePackageConfigHelpers)
  configure_package_config_file(
    "cmake/${PROJECT_NAME}Config.cmake.in"
    "${PROJECT_BINARY_DIR}/cmake/${PROJECT_NAME}Config.cmake"
    INSTALL_DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}"
  )
  write_basic_package_version_file(
    "${PROJECT_BINARY_DIR}/cmake/${PROJECT_NAME}ConfigVersion.cmake"
    COMPATIBILITY SameMajorVersion
  )
  install(
    EXPORT leveldbTargets
    NAMESPACE leveldb::
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}"
  )
  install(
    FILES
      "${PROJECT_BINARY_DIR}/cmake/${PROJECT_NAME}Config.cmake"
      "${PROJECT_BINARY_DIR}/cmake/${PROJECT_NAME}ConfigVersion.cmake"
    DESTINATION "${CMAKE_INSTALL_LIBDIR}/cmake/${PROJECT_NAME}"
  )
endif(LEVELDB_INSTALL)
