set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
find_package(Qt6 6.4 REQUIRED COMPONENTS Core Gui Widgets)

# Everything except main(), shared with the tests
add_library(XvYuvEditorUi STATIC
  resources/app.qrc
  src/Canvas.cpp src/Canvas.h
  src/Dialogs.cpp src/Dialogs.h
  src/FormatBox.cpp src/FormatBox.h
  src/MainWindow.cpp src/MainWindow.h
  src/Panel.cpp src/Panel.h
  src/Player.cpp src/Player.h
  src/Theme.cpp src/Theme.h
  src/Timeline.cpp src/Timeline.h)
target_include_directories(XvYuvEditorUi PUBLIC src)
target_link_libraries(XvYuvEditorUi PUBLIC XvMedia Qt6::Core Qt6::Gui Qt6::Widgets Threads::Threads)

add_executable(XvYuvEditor src/main.cpp)
target_link_libraries(XvYuvEditor PRIVATE XvYuvEditorUi)
target_compile_definitions(XvYuvEditor PRIVATE "XV_VERSION=\"${PROJECT_VERSION}\"")
if(WIN32)
  set_target_properties(XvYuvEditor PROPERTIES WIN32_EXECUTABLE ON)
  target_sources(XvYuvEditor PRIVATE resources/xvyuveditor.rc)
  if(MSVC)
    target_link_options(XvYuvEditor PRIVATE /MANIFEST:NO) # comes from the .rc file
  endif()
else()
  install(FILES resources/xvyuveditor.desktop DESTINATION "${CMAKE_INSTALL_DATADIR}/applications")
  install(FILES resources/xvyuveditor.png DESTINATION "${CMAKE_INSTALL_DATADIR}/icons/hicolor/256x256/apps")
endif()
install(TARGETS XvYuvEditor RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}")
