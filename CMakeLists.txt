# SPDX-License-Identifier: GPL-3.0-or-later
#
# GV-USB2-Universal — CMake build for the userspace parts: libgvusb2, the
# portable tools and the offline tests, plus (Windows) the DirectShow
# capture filter DLL. Linux keeps its Makefile for the kernel driver and
# the V4L2 tools.
#
# Windows (MSYS2 UCRT64 shell):
#   pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,pkgconf,libusb}
#   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
#   cmake --build build && ctest --test-dir build
# gives build/gvusb2-dshow.dll and build/gvusb2-capture.exe, linked
# statically (libusb, winpthread, libgcc, libstdc++): no MSYS2 DLLs needed.

cmake_minimum_required(VERSION 3.20)
project(GV-USB2-Universal VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(LIBUSB REQUIRED libusb-1.0)

option(GVUSB2_STATIC "Link libusb and the C/C++ runtimes statically" ${WIN32})

# Windows: libusb 1.0.30 with packaging/windows/libusb-1.0.30-composite-subapi.patch,
# built by scripts/windows/build-libusb.sh. Stock libusb cannot open the stick
# with libusbK on Interface 0 and WinUSB on Interface 2 (ERROR_ACCESS_DENIED).
set(GVUSB2_LIBUSB_DIR "${CMAKE_SOURCE_DIR}/build/libusb" CACHE PATH
    "patched static libusb (scripts/windows/build-libusb.sh)")

if(GVUSB2_STATIC)
  if(WIN32 AND NOT LIBUSB_STATIC_LIB AND EXISTS "${GVUSB2_LIBUSB_DIR}/lib/libusb-1.0.a")
    set(LIBUSB_STATIC_LIB "${GVUSB2_LIBUSB_DIR}/lib/libusb-1.0.a" CACHE FILEPATH
        "static libusb" FORCE)
  endif()
  find_library(LIBUSB_STATIC_LIB NAMES libusb-1.0.a
               HINTS ${LIBUSB_LIBRARY_DIRS} REQUIRED)
  message(STATUS "libusb (static): ${LIBUSB_STATIC_LIB}")
  if(WIN32 AND NOT LIBUSB_STATIC_LIB MATCHES "build-libusb|/libusb/lib/|libusb-patched")
    message(WARNING "Linking stock libusb: a GV-USB2 with libusbK on Interface 0 and "
                    "WinUSB on Interface 2 will fail to open. Run "
                    "scripts/windows/build-libusb.sh build/libusb first (see "
                    "docs/INSTALL-WINDOWS.md).")
  endif()
  set(GVUSB2_USB_LIBS ${LIBUSB_STATIC_LIB})
  if(APPLE)
    list(APPEND GVUSB2_USB_LIBS "-framework IOKit" "-framework CoreFoundation"
         "-framework Security")
  endif()
else()
  set(GVUSB2_USB_LIBS ${LIBUSB_LINK_LIBRARIES})
endif()

# ---------------------------------------------------------------- library
add_library(gvusb2 STATIC
  src/libgvusb2/core.c src/libgvusb2/reg.c src/libgvusb2/i2c.c
  src/libgvusb2/stk1150.c src/libgvusb2/tw9910.c src/libgvusb2/stream.c
  src/libgvusb2/assemble.c src/libgvusb2/deliver.c src/libgvusb2/audio.c
  src/libgvusb2/avlock.c src/libgvusb2/audgap.c)
target_include_directories(gvusb2 PUBLIC src/libgvusb2)
target_include_directories(gvusb2 SYSTEM PUBLIC ${LIBUSB_INCLUDE_DIRS}/..)
target_compile_definitions(gvusb2 PRIVATE _GNU_SOURCE)
target_compile_options(gvusb2 PRIVATE -Wall -Wextra)
target_link_libraries(gvusb2 PUBLIC ${GVUSB2_USB_LIBS} Threads::Threads)
if(UNIX)
  target_link_libraries(gvusb2 PUBLIC m)
endif()

set(GVUSB2_STATIC_LINK "")
if(GVUSB2_STATIC AND MINGW)
  set(GVUSB2_STATIC_LINK -static -static-libgcc -static-libstdc++)
endif()

# ------------------------------------------------------------------ tools
add_executable(gvusb2-capture src/tools/gvusb2-capture.c)
target_compile_options(gvusb2-capture PRIVATE -Wall -Wextra)
target_link_libraries(gvusb2-capture PRIVATE gvusb2)
target_link_options(gvusb2-capture PRIVATE ${GVUSB2_STATIC_LINK})
add_executable(gvusb2-vbi-probe src/tools/gvusb2-vbi-probe.c)
target_compile_options(gvusb2-vbi-probe PRIVATE -Wall -Wextra)
target_link_libraries(gvusb2-vbi-probe PRIVATE gvusb2)
if(NOT MSVC)
  target_link_libraries(gvusb2-vbi-probe PRIVATE m)
endif()
target_link_options(gvusb2-vbi-probe PRIVATE ${GVUSB2_STATIC_LINK})

# ------------------------------------------------------------------ tests
enable_testing()
add_executable(test-assembler tests/test-assembler.c)
target_link_libraries(test-assembler PRIVATE gvusb2)
target_link_options(test-assembler PRIVATE ${GVUSB2_STATIC_LINK})
add_test(NAME assembler COMMAND test-assembler)
add_executable(test-avlock tests/test-avlock.c)
target_compile_options(test-avlock PRIVATE -Wall -Wextra)
target_link_libraries(test-avlock PRIVATE gvusb2)
target_link_options(test-avlock PRIVATE ${GVUSB2_STATIC_LINK})
add_test(NAME avlock COMMAND test-avlock)
add_executable(test-audio-lock tests/test-audio-lock.c)
target_compile_definitions(test-audio-lock PRIVATE _GNU_SOURCE)
target_compile_options(test-audio-lock PRIVATE -Wall -Wextra)
target_link_libraries(test-audio-lock PRIVATE gvusb2)
target_link_options(test-audio-lock PRIVATE ${GVUSB2_STATIC_LINK})
add_test(NAME audio-lock COMMAND test-audio-lock)
add_executable(test-audgap tests/test-audgap.c)
target_compile_options(test-audgap PRIVATE -Wall -Wextra)
target_link_libraries(test-audgap PRIVATE gvusb2)
target_link_options(test-audgap PRIVATE ${GVUSB2_STATIC_LINK})
add_test(NAME audgap COMMAND test-audgap)
add_executable(test-vbi tests/test-vbi.c)
target_compile_options(test-vbi PRIVATE -Wall -Wextra)
target_link_libraries(test-vbi PRIVATE gvusb2)
target_link_options(test-vbi PRIVATE ${GVUSB2_STATIC_LINK})
add_test(NAME vbi COMMAND test-vbi)

# ------------------------------------------------- Windows DirectShow DLL
if(WIN32)
  add_library(gvusb2-dshow SHARED
    src/windows/dshow/common.cpp src/windows/dshow/formats.cpp src/windows/dshow/controls.cpp
    src/windows/dshow/session.cpp src/windows/dshow/filter.cpp
    src/windows/dshow/dllmain.cpp src/windows/dshow/gvusb2-dshow.def)
  set_target_properties(gvusb2-dshow PROPERTIES PREFIX "" OUTPUT_NAME "gvusb2-dshow")
  target_compile_definitions(gvusb2-dshow PRIVATE UNICODE _UNICODE)
  target_compile_options(gvusb2-dshow PRIVATE -Wall -Wextra -Wno-unknown-pragmas)
  target_link_libraries(gvusb2-dshow PRIVATE gvusb2 strmiids ole32 oleaut32 uuid
                        advapi32 shell32)
  target_link_options(gvusb2-dshow PRIVATE ${GVUSB2_STATIC_LINK})
endif()
