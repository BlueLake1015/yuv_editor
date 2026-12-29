# YUV formats, scaling, colour conversion. Needs nothing but the standard library.
add_library(XvPixel SHARED
  include/XvPixel/XvColor.h
  include/XvPixel/XvFormat.h
  include/XvPixel/XvParallel.h
  include/XvPixel/XvPicture.h
  include/XvPixel/XvPixelExport.h
  include/XvPixel/XvProcessor.h
  include/XvPixel/XvRender.h
  src/XvColor.cpp
  src/XvColorPipeline.cpp
  src/XvColorPipeline.h
  src/XvFormat.cpp
  src/XvPack.cpp
  src/XvParallel.cpp
  src/XvPicture.cpp
  src/XvProcessor.cpp
  src/XvRender.cpp
  src/XvResample.cpp
  src/XvResample.h)
add_library(Xv::XvPixel ALIAS XvPixel)
set_target_properties(XvPixel PROPERTIES VERSION ${PROJECT_VERSION} SOVERSION ${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR})
if(WIN32)
  set_target_properties(XvPixel PROPERTIES PREFIX "")
endif()
target_compile_definitions(XvPixel PRIVATE XVPIXEL_BUILD)
target_include_directories(XvPixel PUBLIC "$<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>"
  "$<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>")
target_link_libraries(XvPixel PRIVATE Threads::Threads)
install(TARGETS XvPixel RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}" LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
  ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}")
install(DIRECTORY include/XvPixel DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
