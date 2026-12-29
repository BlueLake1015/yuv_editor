cmake_minimum_required(VERSION 3.21)
project(XvYuvEditor VERSION 0.1.0 LANGUAGES C CXX DESCRIPTION "YUV editor for Windows and Linux")

option(XV_BUILD_APP "Build the Qt program (off: only the libraries)" ON)
option(XV_BUILD_TESTS "Build the tests" ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

list(PREPEND CMAKE_MODULE_PATH "${PROJECT_SOURCE_DIR}/cmake")
include(GNUInstallDirs)

# Programs and libraries are in one folder, as in the installed program on Windows
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/bin")
if(NOT WIN32)
  set(CMAKE_INSTALL_RPATH "$ORIGIN:$ORIGIN/../${CMAKE_INSTALL_LIBDIR}")
endif()

if(MSVC)
  add_compile_options(/W4 /utf-8 /permissive- /wd4251) # 4251: see vs/XvYuvEditor.props
  add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
else()
  add_compile_options(-Wall -Wextra)
endif()

find_package(Threads REQUIRED)
find_package(FFmpeg 6.1 REQUIRED COMPONENTS avcodec avformat avutil swscale)
find_package(LibVLC 3.0)
if(NOT LibVLC_FOUND)
  message(FATAL_ERROR "libVLC 3 not found. Linux: install libvlc-dev and vlc-plugin-base. "
    "Windows: set LIBVLC_ROOT to the unpacked vlc-3.0.x-win64.7z of videolan.org.")
endif()

add_subdirectory(libs/XvPixel)
add_subdirectory(libs/XvMedia)
if(XV_BUILD_TESTS)
  enable_testing()
endif()
if(XV_BUILD_APP)
  add_subdirectory(app)
endif()
if(XV_BUILD_TESTS)
  add_subdirectory(tests)
endif()
