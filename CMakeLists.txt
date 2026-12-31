
cmake_minimum_required(VERSION 3.16)
project(wiki-record VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)

pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
pkg_check_modules(GST REQUIRED gstreamer-1.0)
pkg_check_modules(GIOUNIX REQUIRED gio-unix-2.0)
pkg_check_modules(X11 x11)
pkg_check_modules(APPIND ayatana-appindicator3-0.1)

add_executable(wiki-record
  src/main.cpp
  src/config.cpp
  src/recorder.cpp
  src/portal.cpp
  src/audio.cpp
  src/region_selector.cpp
  src/screenshot.cpp
  src/shortcuts.cpp
  src/tray.cpp
  src/main_window.cpp
  src/zoom_tracker.cpp
  src/zoom_export.cpp
  src/evdev_click.cpp
  src/click_sound.cpp
  src/camera.cpp
  src/border.cpp
  src/privacy_blur.cpp
  src/laser_overlay.cpp
  src/laser_capture.cpp
  src/laser_toolbar.cpp
  src/blur_export.cpp
  src/blur_editor.cpp
)

target_include_directories(wiki-record PRIVATE
  ${GTK3_INCLUDE_DIRS}
  ${GST_INCLUDE_DIRS}
  ${GIOUNIX_INCLUDE_DIRS}
)

target_link_libraries(wiki-record PRIVATE
  ${GTK3_LIBRARIES}
  ${GST_LIBRARIES}
  ${GIOUNIX_LIBRARIES}
)

target_compile_options(wiki-record PRIVATE
  -Wall
  -Wextra
  -Wno-unused-parameter
)

target_compile_definitions(wiki-record PRIVATE
  WR_VERSION="${PROJECT_VERSION}"
)

if(X11_FOUND)
  target_compile_definitions(wiki-record PRIVATE WR_HAVE_X11=1)
  target_include_directories(wiki-record PRIVATE ${X11_INCLUDE_DIRS})
  target_link_libraries(wiki-record PRIVATE ${X11_LIBRARIES})
  pkg_check_modules(CAIRO_XLIB cairo-xlib)
  if(CAIRO_XLIB_FOUND)
    target_compile_definitions(wiki-record PRIVATE WR_HAVE_CAIRO_XLIB=1)
    target_include_directories(wiki-record PRIVATE ${CAIRO_XLIB_INCLUDE_DIRS})
    target_link_libraries(wiki-record PRIVATE ${CAIRO_XLIB_LIBRARIES})
  endif()
else()
  message(WARNING "libx11-dev not found: global shortcuts disabled")
endif()

if(APPIND_FOUND)
  target_compile_definitions(wiki-record PRIVATE WR_HAVE_APPINDICATOR=1)
  target_include_directories(wiki-record PRIVATE ${APPIND_INCLUDE_DIRS})
  target_link_libraries(wiki-record PRIVATE ${APPIND_LIBRARIES})
else()
  message(WARNING "libayatana-appindicator3-dev not found: tray icon disabled")
endif()

include(GNUInstallDirs)

install(TARGETS wiki-record
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)

install(FILES data/wiki-record.desktop
  DESTINATION ${CMAKE_INSTALL_DATADIR}/applications
)

install(FILES data/wiki-record.svg
  DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps
)

install(FILES LICENSE
  DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/wiki-record
)

# Libraries for smart zoom
pkg_check_modules(GSTZOOM REQUIRED gstreamer-app-1.0 gstreamer-video-1.0)
target_include_directories(wiki-record PRIVATE ${GSTZOOM_INCLUDE_DIRS})
target_link_libraries(wiki-record PRIVATE ${GSTZOOM_LIBRARIES})
