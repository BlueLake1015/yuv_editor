# Finds FFmpeg and defines FFmpeg::<component> targets.
#
# FFMPEG_ROOT (CMake or environment variable) selects a directory with include/
# and lib/, as in the "shared" builds published for Windows. Otherwise pkg-config
# and the default search paths are used.

set(_ff_root "${FFMPEG_ROOT}")
if(NOT _ff_root AND DEFINED ENV{FFMPEG_ROOT})
  set(_ff_root "$ENV{FFMPEG_ROOT}")
endif()

if(NOT _ff_root)
  find_package(PkgConfig QUIET)
endif()

set(_ff_required)
foreach(_c IN LISTS FFmpeg_FIND_COMPONENTS)
  if(_ff_root)
    find_path(FFmpeg_${_c}_INCLUDE_DIR "lib${_c}/version.h" PATHS "${_ff_root}/include" NO_DEFAULT_PATH
              NO_CMAKE_FIND_ROOT_PATH)
    set(_dirs "${_ff_root}/lib")
    if(MSVC)
      list(PREPEND _dirs "${_ff_root}/lib/msvc")
    endif()
    find_library(FFmpeg_${_c}_LIBRARY NAMES ${_c} PATHS ${_dirs} NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  else()
    if(PkgConfig_FOUND)
      pkg_check_modules(PC_FF_${_c} QUIET lib${_c})
    endif()
    find_path(FFmpeg_${_c}_INCLUDE_DIR "lib${_c}/version.h" HINTS ${PC_FF_${_c}_INCLUDE_DIRS} PATH_SUFFIXES ffmpeg)
    find_library(FFmpeg_${_c}_LIBRARY NAMES ${_c} HINTS ${PC_FF_${_c}_LIBRARY_DIRS})
  endif()
  mark_as_advanced(FFmpeg_${_c}_INCLUDE_DIR FFmpeg_${_c}_LIBRARY)
  list(APPEND _ff_required FFmpeg_${_c}_LIBRARY FFmpeg_${_c}_INCLUDE_DIR)
  if(FFmpeg_${_c}_LIBRARY AND FFmpeg_${_c}_INCLUDE_DIR)
    set(FFmpeg_${_c}_FOUND TRUE)
    if(NOT TARGET FFmpeg::${_c})
      add_library(FFmpeg::${_c} UNKNOWN IMPORTED)
      set_target_properties(FFmpeg::${_c} PROPERTIES
        IMPORTED_LOCATION "${FFmpeg_${_c}_LIBRARY}"
        INTERFACE_INCLUDE_DIRECTORIES "${FFmpeg_${_c}_INCLUDE_DIR}")
    endif()
  endif()
endforeach()

# FFmpeg 6.1 = libavcodec 60.31
if(FFmpeg_avcodec_INCLUDE_DIR)
  set(_major 0)
  set(_minor 0)
  foreach(_f version_major.h version.h)
    if(EXISTS "${FFmpeg_avcodec_INCLUDE_DIR}/libavcodec/${_f}")
      file(STRINGS "${FFmpeg_avcodec_INCLUDE_DIR}/libavcodec/${_f}" _lines
           REGEX "^#define LIBAVCODEC_VERSION_(MAJOR|MINOR) +[0-9]+")
      foreach(_l IN LISTS _lines)
        if(_l MATCHES "MAJOR +([0-9]+)")
          set(_major ${CMAKE_MATCH_1})
        elseif(_l MATCHES "MINOR +([0-9]+)")
          set(_minor ${CMAKE_MATCH_1})
        endif()
      endforeach()
    endif()
  endforeach()
  set(FFmpeg_avcodec_VERSION "${_major}.${_minor}")
  if(_major EQUAL 60)
    set(FFmpeg_VERSION 6.0)
    if(_minor GREATER_EQUAL 31)
      set(FFmpeg_VERSION 6.1)
    endif()
  else()
    math(EXPR _release "${_major} - 54")
    set(FFmpeg_VERSION "${_release}.0")
  endif()
endif()

include(FindPackageHandleStandardArgs)
find_package_handle_standard_args(FFmpeg REQUIRED_VARS ${_ff_required} VERSION_VAR FFmpeg_VERSION HANDLE_COMPONENTS)
