cmake_minimum_required(VERSION 3.21)
project(waddle VERSION 0.3.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

include(GNUInstallDirs)

set(WADDLE_APP_ID "io.github.moeMohammad.Waddle")

# No qt6-qtbase-devel installed? Use the rootless sysroot made by packaging/qt-sysroot.sh.
set(WADDLE_QT_SYSROOT "${CMAKE_SOURCE_DIR}/third_party/qt-sysroot/usr")
if(NOT EXISTS "/usr/lib64/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake"
   AND NOT EXISTS "/usr/lib/x86_64-linux-gnu/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake"
   AND EXISTS "${WADDLE_QT_SYSROOT}/lib64/cmake/Qt6Widgets/Qt6WidgetsConfig.cmake")
  message(STATUS "Using Qt development files from ${WADDLE_QT_SYSROOT}")
  list(PREPEND CMAKE_PREFIX_PATH "${WADDLE_QT_SYSROOT}")
endif()

find_package(Qt6 6.6 REQUIRED COMPONENTS Widgets Network DBus PrintSupport)

# --- MuPDF -------------------------------------------------------------
# Three ways to find MuPDF, in order:
#   1. WADDLE_MUPDF_DIR: a MuPDF source tree built with `make libs`
#      (static libmupdf.a + libmupdf-third.a; see packaging/build-mupdf.sh).
#      Nothing MuPDF-related is needed at runtime.
#   2. pkg-config (distro mupdf-devel / libmupdf-dev).
#   3. Plain find_library fallback.
set(WADDLE_MUPDF_DIR "" CACHE PATH "MuPDF source tree built with 'make libs' (static linking)")
if(NOT WADDLE_MUPDF_DIR AND EXISTS "${CMAKE_SOURCE_DIR}/third_party/mupdf/build/release/libmupdf.a")
  set(WADDLE_MUPDF_DIR "${CMAKE_SOURCE_DIR}/third_party/mupdf")
endif()

if(NOT WADDLE_MUPDF_DIR)
  find_package(PkgConfig QUIET)
  if(PkgConfig_FOUND)
    pkg_check_modules(MUPDF IMPORTED_TARGET mupdf)
  endif()
endif()

set(WADDLE_ICON_SIZES 16 24 32 48 64 128 256 512)
set(WADDLE_ICON_FILES "")
foreach(s IN LISTS WADDLE_ICON_SIZES)
  list(APPEND WADDLE_ICON_FILES "data/icons/hicolor/${s}x${s}/apps/${WADDLE_APP_ID}.png")
endforeach()

# Everything except main() lives in a static library shared with the tests.
add_library(waddle_core STATIC
  src/app/MainWindow.cpp src/app/SingleInstance.cpp src/app/Settings.cpp
  src/app/AboutDialog.cpp src/app/PreferencesDialog.cpp src/app/Updater.cpp src/app/UpdateManager.cpp
  src/mupdf/MuContext.cpp src/mupdf/Document.cpp src/mupdf/ReplacementFile.cpp
  src/mupdf/RichText.cpp src/mupdf/PageText.cpp
  src/render/RenderQueue.cpp src/render/PageCache.cpp
  src/view/DocumentTab.cpp src/view/DocumentView.cpp src/view/Sidebar.cpp src/view/SearchBar.cpp
  src/view/AnnotationPane.cpp
  src/tools/AnnotationController.cpp src/tools/AnnotationExport.cpp
  src/tools/MarkupBar.cpp src/tools/TextBoxEditor.cpp src/tools/StrokeSmoother.cpp src/tools/SelectionController.cpp src/tools/SearchController.cpp
  src/present/PresentationWindow.cpp
  src/print/DocumentPrinter.cpp src/print/PrintDialog.cpp
)
target_include_directories(waddle_core PUBLIC src)
target_link_libraries(waddle_core PUBLIC Qt6::Widgets Qt6::Network Qt6::DBus Qt6::PrintSupport)
target_compile_definitions(waddle_core PUBLIC
  WADDLE_VERSION="${PROJECT_VERSION}"
  WADDLE_APP_ID="${WADDLE_APP_ID}")

if(WADDLE_MUPDF_DIR)
  message(STATUS "Using static MuPDF from ${WADDLE_MUPDF_DIR}")
  target_include_directories(waddle_core PUBLIC "${WADDLE_MUPDF_DIR}/include")
  target_link_libraries(waddle_core PUBLIC
    "${WADDLE_MUPDF_DIR}/build/release/libmupdf.a"
    "${WADDLE_MUPDF_DIR}/build/release/libmupdf-third.a"
    m)
elseif(MUPDF_FOUND)
  target_link_libraries(waddle_core PUBLIC PkgConfig::MUPDF)
else()
  find_path(MUPDF_INCLUDE_DIR mupdf/fitz.h REQUIRED)
  find_library(MUPDF_LIB mupdf REQUIRED)
  find_library(MUPDF_THIRD_LIB mupdf-third)        # only some distros ship it
  target_include_directories(waddle_core PUBLIC ${MUPDF_INCLUDE_DIR})
  target_link_libraries(waddle_core PUBLIC ${MUPDF_LIB})
  if(MUPDF_THIRD_LIB)
    target_link_libraries(waddle_core PUBLIC ${MUPDF_THIRD_LIB})
  endif()
  # Static distro builds need MuPDF's dependencies explicitly. Those that aren't
  # installed are part of MuPDF itself, as after its own `make install`.
  foreach(lib IN ITEMS harfbuzz freetype jbig2dec openjp2 jpeg z gumbo mujs)
    find_library(MUPDF_${lib}_LIB ${lib})
    if(MUPDF_${lib}_LIB)
      target_link_libraries(waddle_core PUBLIC ${MUPDF_${lib}_LIB})
    endif()
  endforeach()
  target_link_libraries(waddle_core PUBLIC m)
endif()

add_executable(waddle src/main.cpp)
target_link_libraries(waddle PRIVATE waddle_core)
qt_add_resources(waddle "app_icons" PREFIX "/icons" BASE "data/icons/hicolor" FILES ${WADDLE_ICON_FILES})

option(WADDLE_BUILD_TESTS "Build the Qt Test suite" ON)
if(WADDLE_BUILD_TESTS)
  find_package(Qt6 REQUIRED COMPONENTS Test)
  enable_testing()
  add_executable(waddle_tests tests/waddle_tests.cpp)
  target_link_libraries(waddle_tests PRIVATE waddle_core Qt6::Test)
  add_test(NAME waddle_tests COMMAND waddle_tests)
  set_tests_properties(waddle_tests PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
  # Pixel alignment again, as on a screen scaled to 125%.
  add_test(NAME fractional_scale COMMAND waddle_tests scrolledPagePixels)
  set_tests_properties(fractional_scale PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;QT_SCALE_FACTOR=1.25")
endif()

# --- Install -------------------------------------------------------------
# The .desktop file uses the absolute binary path so launching works even when
# the install prefix (e.g. ~/.local/bin) is not on the session's PATH.
configure_file(data/${WADDLE_APP_ID}.desktop.in
               ${CMAKE_BINARY_DIR}/${WADDLE_APP_ID}.desktop @ONLY)

install(TARGETS waddle RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
install(FILES ${CMAKE_BINARY_DIR}/${WADDLE_APP_ID}.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/${WADDLE_APP_ID}.metainfo.xml DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)
install(DIRECTORY data/icons/hicolor DESTINATION ${CMAKE_INSTALL_DATADIR}/icons)
# License files, only in packages (packaging/build-packages.sh writes them).
install(DIRECTORY ${CMAKE_BINARY_DIR}/notices/ DESTINATION ${CMAKE_INSTALL_DATADIR}/doc/waddle OPTIONAL)

# --- Packaging ---------------------------------------------------------
set(CPACK_PACKAGE_VENDOR "moeMohammad")
set(CPACK_PACKAGE_CONTACT "Mohammad Mohammad")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "PDF reader with tabs, annotations and presentation mode")
set(CPACK_PACKAGE_HOMEPAGE_URL "https://github.com/moeMohammad/waddle")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_PACKAGING_INSTALL_PREFIX "/usr")

# RPM (Fedora)
set(CPACK_RPM_PACKAGE_LICENSE "AGPL-3.0-or-later")
set(CPACK_RPM_PACKAGE_GROUP "Applications/Office")
set(CPACK_RPM_PACKAGE_REQUIRES "qt6-qtwayland")  # plugin is loaded at runtime, so not auto-detected
set(CPACK_RPM_FILE_NAME RPM-DEFAULT)
# Shared directories belong to filesystem / hicolor-icon-theme, not to us.
set(CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
  /usr/share/applications /usr/share/metainfo /usr/share/icons /usr/share/icons/hicolor
  /usr/share/icons/hicolor/scalable /usr/share/icons/hicolor/scalable/apps)
foreach(s IN LISTS WADDLE_ICON_SIZES)
  list(APPEND CPACK_RPM_EXCLUDE_FROM_AUTO_FILELIST_ADDITION
    /usr/share/icons/hicolor/${s}x${s} /usr/share/icons/hicolor/${s}x${s}/apps)
endforeach()

# DEB (Ubuntu / Debian)
set(CPACK_DEBIAN_PACKAGE_SECTION "graphics")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_DEPENDS "qt6-wayland")
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)

include(CPack)
