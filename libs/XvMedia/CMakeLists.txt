# Import with FFmpeg and libVLC, YUV files, export
add_library(XvMedia SHARED
  include/XvMedia/XvExporter.h
  include/XvMedia/XvMediaExport.h
  include/XvMedia/XvSource.h
  src/XvExporter.cpp
  src/XvFFmpeg.h
  src/XvFFmpegSource.cpp
  src/XvFile.h src/XvMissing.h
  src/XvFrameConverter.cpp
  src/XvRawSource.cpp
  src/XvSource.cpp
  src/XvVlcSource.cpp)
add_library(Xv::XvMedia ALIAS XvMedia)
set_target_properties(XvMedia PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})
if(WIN32)
  set_target_properties(XvMedia PROPERTIES PREFIX "")
endif()
target_compile_definitions(XvMedia PRIVATE XVMEDIA_BUILD)
target_include_directories(XvMedia PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(XvMedia PUBLIC XvPixel
  PRIVATE FFmpeg::avformat FFmpeg::avcodec FFmpeg::swscale FFmpeg::avutil LibVLC::LibVLC Threads::Threads)
install(TARGETS XvMedia RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY include/XvMedia DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
