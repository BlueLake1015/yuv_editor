# Finds libVLC 3 and defines LibVLC::LibVLC.
#   LIBVLC_ROOT  unpacked "vlc-3.0.x-win64.7z" of videolan.org (the .zip has no sdk
#                directory), or a prefix with include/ and lib/
if(NOT LIBVLC_ROOT AND NOT CMAKE_CROSSCOMPILING)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(PC_LIBVLC QUIET libvlc)
  endif()
endif()
if(LIBVLC_ROOT)
  # When cross-compiling, the given directory is outside of the target's root
  find_path(LIBVLC_INCLUDE_DIR vlc/vlc.h PATHS "${LIBVLC_ROOT}/sdk/include" "${LIBVLC_ROOT}/include"
    NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  find_library(LIBVLC_LIBRARY NAMES libvlc vlc PATHS "${LIBVLC_ROOT}/sdk/lib" "${LIBVLC_ROOT}/lib"
    NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
else()
  find_path(LIBVLC_INCLUDE_DIR vlc/vlc.h HINTS ${PC_LIBVLC_INCLUDE_DIRS})
  find_library(LIBVLC_LIBRARY NAMES libvlc vlc HINTS ${PC_LIBVLC_LIBRARY_DIRS})
endif()
if(LIBVLC_INCLUDE_DIR AND EXISTS "${LIBVLC_INCLUDE_DIR}/vlc/libvlc_version.h")
  file(STRINGS "${LIBVLC_INCLUDE_DIR}/vlc/libvlc_version.h" lines REGEX "define LIBVLC_VERSION_(MAJOR|MINOR|REVISION) ")
  string(REGEX MATCHALL "\\([0-9]+\\)" numbers "${lines}")
  string(REGEX REPLACE "[()]" "" numbers "${numbers}")
  string(REPLACE ";" "." LIBVLC_VERSION "${numbers}")
endif()
include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(LibVLC REQUIRED_VARS LIBVLC_LIBRARY LIBVLC_INCLUDE_DIR VERSION_VAR LIBVLC_VERSION)
if(LibVLC_FOUND AND NOT TARGET LibVLC::LibVLC)
  add_library(LibVLC::LibVLC UNKNOWN IMPORTED)
  set_target_properties(LibVLC::LibVLC PROPERTIES IMPORTED_LOCATION "${LIBVLC_LIBRARY}"
    INTERFACE_INCLUDE_DIRECTORIES "${LIBVLC_INCLUDE_DIR}")
endif()
mark_as_advanced(LIBVLC_INCLUDE_DIR LIBVLC_LIBRARY)
