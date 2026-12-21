cmake_minimum_required(VERSION 3.21)
if(CMAKE_HOST_APPLE)
  list(APPEND CMAKE_PROGRAM_PATH /opt/local/bin /opt/local/libexec/qt6/bin)
endif()
project(Printypo LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

option(BUILD_TESTING "Build the Printypo test suite" ON)
option(PRINTYPO_WITH_CUPS "Enable printing through CUPS" ${UNIX})

if(MSVC)
  add_compile_options(/utf-8 /permissive- /Zc:__cplusplus /bigobj)
endif()

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Gui Concurrent Network)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  find_package(Qt6 6.4 REQUIRED COMPONENTS DBus)
endif()
find_package(ZLIB REQUIRED)

find_program(LRELEASE_EXECUTABLE NAMES lrelease-qt6 lrelease-qt lrelease
  HINTS /usr/lib/qt6/bin /usr/lib64/qt6/bin)
if(NOT LRELEASE_EXECUTABLE)
  message(FATAL_ERROR "lrelease from the Qt Linguist tools is required for the translations.")
endif()

set(PRINTYPO_LOCALES en uk hu zh_CN hi es fr pt ja de it)

find_path(LCMS2_INCLUDE_DIR NAMES lcms2.h)
find_library(LCMS2_LIBRARY NAMES lcms2 liblcms2 lcms)
if(NOT LCMS2_INCLUDE_DIR OR NOT LCMS2_LIBRARY)
  message(FATAL_ERROR "LittleCMS2 (lcms2) development files are required.")
endif()

add_library(printypo_core STATIC
  src/document/Document.cpp
  src/document/LayoutEngine.cpp
  src/document/PhotoItem.cpp
  src/document/CanvasController.cpp
  src/ui/PagesPanel.cpp
  src/ui/BatchPhotos.cpp
  src/document/ProjectStore.cpp
  src/document/RecoveryStore.cpp
  src/imaging/ToneEngine.cpp
  src/printing/JobJournal.cpp
  src/printing/JobController.cpp
  src/printing/PaperCatalog.cpp
  src/printing/PrinterPresetRepository.cpp
  src/document/PaperGeometry.cpp
  src/printing/PrinterCapabilities.cpp
  src/printing/PrinterAdapter.cpp
  src/imaging/ImageSource.cpp
  src/imaging/ColorPipeline.cpp
  src/document/PageRenderer.cpp
  src/document/CollageTemplates.cpp
  src/document/SheetLayout.cpp
  src/ui/SheetToolsDialog.cpp
  src/ui/PaperLegend.cpp
  src/ui/ShortcutsDialog.cpp
  src/document/SlotGeometry.cpp
  src/document/SlotLayoutEngine.cpp
  src/document/TextGeometry.cpp
  src/ui/TextDialog.cpp
  src/ui/TemplateBrowserDialog.cpp
  src/ui/DesktopPortal.cpp
  src/ui/MainWindow.cpp
  src/ui/ActionIcons.cpp
  src/ui/Translation.cpp
  src/ui/AboutDialog.cpp
  src/app/AppSettings.cpp
  resources/resources.qrc
)
target_include_directories(printypo_core PUBLIC
  src/app src/ui src/printing src/imaging src/document
  ${LCMS2_INCLUDE_DIR})
target_link_libraries(printypo_core
  PUBLIC Qt6::Widgets Qt6::Gui Qt6::Concurrent Qt6::Network ${LCMS2_LIBRARY} ZLIB::ZLIB)
target_compile_definitions(printypo_core PUBLIC PRINTYPO_WITH_CUPS=$<BOOL:${PRINTYPO_WITH_CUPS}>)
if(APPLE AND CMAKE_CXX_COMPILER_ID STREQUAL "AppleClang")
  include(CheckCXXSourceCompiles)
  check_cxx_source_compiles("
    #include <stop_token>
    int main() { std::stop_source stop; return stop.stop_requested(); }
  " PRINTYPO_HAS_STOP_TOKEN)
  if(NOT PRINTYPO_HAS_STOP_TOKEN)
    target_compile_options(printypo_core PUBLIC -fexperimental-library)
    target_link_options(printypo_core PUBLIC -fexperimental-library)
  endif()
endif()
if(PRINTYPO_WITH_CUPS)
  find_path(CUPS_INCLUDE_DIR NAMES cups/cups.h REQUIRED)
  find_library(CUPS_LIBRARY NAMES cups REQUIRED)
  target_sources(printypo_core PRIVATE
    src/printing/CupsBackend.cpp
    src/printing/LegacyPpdReader.cpp
    src/printing/PrinterCatalog.cpp)
  target_include_directories(printypo_core PUBLIC ${CUPS_INCLUDE_DIR})
  target_link_libraries(printypo_core PUBLIC ${CUPS_LIBRARY})
elseif(WIN32)
  target_sources(printypo_core PRIVATE
    src/printing/WindowsBackend.cpp
    src/printing/WindowsIpp.cpp
    src/printing/WindowsPrintSchema.cpp)
  target_link_libraries(printypo_core PRIVATE winspool gdi32 ole32 prntvpt)
else()
  target_sources(printypo_core PRIVATE src/printing/PdfOnlyBackend.cpp)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_libraries(printypo_core PRIVATE Qt6::DBus)
endif()
if(NOT MSVC)
  target_compile_options(printypo_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

set(qm_dir "${CMAKE_CURRENT_BINARY_DIR}/l10n")
set(PRINTYPO_QM_FILES "")
foreach(locale ${PRINTYPO_LOCALES})
  set(ts_file "${CMAKE_CURRENT_SOURCE_DIR}/resources/l10n/${locale}.ts")
  set(qm_file "${qm_dir}/${locale}.qm")
  if(NOT EXISTS "${ts_file}")
    message(FATAL_ERROR "Missing translation source ${ts_file}")
  endif()
  add_custom_command(
    OUTPUT "${qm_file}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${qm_dir}"
    COMMAND "${LRELEASE_EXECUTABLE}" -silent "${ts_file}" -qm "${qm_file}"
    DEPENDS "${ts_file}"
    COMMENT "Compiling ${locale} translation"
    VERBATIM)
  list(APPEND PRINTYPO_QM_FILES "${qm_file}")
endforeach()

add_custom_target(printypo_translations DEPENDS ${PRINTYPO_QM_FILES})

add_library(printypo_resources OBJECT)
add_dependencies(printypo_resources printypo_translations)
qt_add_resources(printypo_resources "printypo_l10n"
  PREFIX "/l10n"
  BASE "${qm_dir}"
  FILES ${PRINTYPO_QM_FILES})

add_custom_target(printypo_version
  COMMAND ${CMAKE_COMMAND} "-Dversion=${PRINTYPO_VERSION}" -P "${CMAKE_CURRENT_SOURCE_DIR}/tools/version.cmake"
  BYPRODUCTS Version.h
  VERBATIM)
add_executable(printypo WIN32 src/app/main.cpp)
if(WIN32)
  target_sources(printypo PRIVATE resources/printypo.rc)
  target_include_directories(printypo PRIVATE resources)
  set_target_properties(printypo PROPERTIES OUTPUT_NAME Printypo)
  if(MSVC)
    set(CMAKE_INSTALL_SYSTEM_RUNTIME_DESTINATION ".")
    include(InstallRequiredSystemLibraries)
  endif()
  install(TARGETS printypo RUNTIME DESTINATION ".")
elseif(APPLE)
  string(REGEX MATCH "^[0-9]+[.][0-9]+[.][0-9]+" bundle_version "${PRINTYPO_VERSION}")
  if(NOT bundle_version)
    set(bundle_version "0.0.0")
  endif()
  set_target_properties(printypo PROPERTIES
    OUTPUT_NAME Printypo
    MACOSX_BUNDLE TRUE
    MACOSX_BUNDLE_SHORT_VERSION_STRING "${bundle_version}"
    MACOSX_BUNDLE_BUNDLE_VERSION "${bundle_version}"
    MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/resources/macos/Info.plist.in")
endif()
add_dependencies(printypo printypo_version)
target_include_directories(printypo PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(printypo PRIVATE printypo_core printypo_resources)
add_custom_target(run COMMAND printypo WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" USES_TERMINAL)

if(BUILD_TESTING)
  find_package(Qt6 6.4 REQUIRED COMPONENTS Test)
  find_program(LUPDATE_EXECUTABLE NAMES lupdate-qt6 lupdate-qt lupdate
    HINTS /usr/lib/qt6/bin /usr/lib64/qt6/bin)
  if(NOT LUPDATE_EXECUTABLE)
    message(FATAL_ERROR "lupdate from the Qt Linguist tools is required for translation tests.")
  endif()
  enable_testing()

  add_test(NAME tst_version COMMAND printypo --version)
  set_tests_properties(tst_version PROPERTIES
    ENVIRONMENT "QT_QPA_PLATFORM=invalid"
    PASS_REGULAR_EXPRESSION "^printypo (dev|[0-9]+[.][0-9]+[.][0-9]+)")

  file(GLOB_RECURSE translation_sources CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp" "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h")
  set(source_messages "${CMAKE_CURRENT_BINARY_DIR}/source_messages.ts")
  add_custom_command(
    OUTPUT "${source_messages}"
    COMMAND "${LUPDATE_EXECUTABLE}" ${translation_sources}
      -locations none -no-obsolete -source-language en -target-language en -ts "${source_messages}"
    DEPENDS ${translation_sources}
    COMMENT "Extracting source messages for the translation tests"
    VERBATIM)
  add_custom_target(printypo_source_messages DEPENDS "${source_messages}")

  set(ui_test_environment
    QT_QPA_PLATFORM=offscreen DBUS_SESSION_BUS_ADDRESS=unix:path=/dev/null
    PRINTYPO_NO_CUPS=1 PRINTYPO_NO_SETTINGS=1 PRINTYPO_NO_RECOVERY=1 PRINTYPO_NO_UPDATE_CHECK=1)

  function(printypo_test name)
    add_executable(${name} tests/${name}.cpp)
    target_link_libraries(${name} PRIVATE printypo_core printypo_resources Qt6::Test)
    target_compile_definitions(${name} PRIVATE
      PRINTYPO_EVIDENCE_DIR="${CMAKE_BINARY_DIR}/evidence"
      PRINTYPO_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
    add_test(NAME ${name} COMMAND ${ARGN} $<TARGET_FILE:${name}> WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${ui_test_environment}")
  endfunction()

  printypo_test(tst_slot_ui)
  printypo_test(tst_pdf_streaming)
  printypo_test(tst_sheet_ui)
  printypo_test(tst_daily_flow)
  printypo_test(tst_canvas_cache)

  add_test(NAME tst_canvas_cache_hidpi COMMAND tst_canvas_cache WORKING_DIRECTORY ${CMAKE_SOURCE_DIR})
  set_tests_properties(tst_canvas_cache_hidpi PROPERTIES ENVIRONMENT
    "${ui_test_environment};QT_SCALE_FACTOR=2")

  printypo_test(tst_ui_screens)
  set(screen_assets "${CMAKE_SOURCE_DIR}/docs/assets")
  set(screen_photo "${CMAKE_CURRENT_BINARY_DIR}/kachanivka.png")
  set(screen_capture "${CMAKE_CURRENT_BINARY_DIR}/screenshot.png")
  set(screen_environment ${ui_test_environment} QT_SCALE_FACTOR=2
    "PRINTYPO_TEST_PHOTO=${screen_photo}" "PRINTYPO_SCREENSHOT=${screen_capture}")
  set(screen_palette "split[a][b];[a]palettegen=reserve_transparent=0[p];[b][p]paletteuse=dither=bayer:bayer_scale=4")
  add_custom_target(screens
    COMMAND ffmpeg -loglevel error -y -i "${screen_assets}/kachanivka.webp" -frames:v 1 "${screen_photo}"
    COMMAND "${CMAKE_COMMAND}" -E env ${screen_environment} PRINTYPO_THEME=dark
      $<TARGET_FILE:tst_ui_screens> captureReadme
    COMMAND ffmpeg -loglevel error -y -i "${screen_capture}" -filter_complex "${screen_palette}"
      -compression_level 9 -frames:v 1 "${screen_assets}/screenshot.png"
    COMMAND "${CMAKE_COMMAND}" -E env ${screen_environment} PRINTYPO_THEME=light
      $<TARGET_FILE:tst_ui_screens> captureReadme
    COMMAND ffmpeg -loglevel error -y -i "${screen_capture}" -filter_complex "${screen_palette}"
      -compression_level 9 -frames:v 1 "${screen_assets}/screenshot-light.png"
    VERBATIM)

  printypo_test(tst_first_sheet_pdf)
  printypo_test(tst_template_browser)
  printypo_test(tst_window_smoke)
  printypo_test(tst_import_color)
  printypo_test(tst_layout)
  printypo_test(tst_canvas_edits)
  if(PRINTYPO_WITH_CUPS)
    printypo_test(tst_job_controller)
    printypo_test(tst_printer_options)
    printypo_test(tst_cups)
    add_dependencies(tst_cups printypo)
    target_compile_definitions(tst_cups PRIVATE PRINTYPO_BINARY="$<TARGET_FILE:printypo>")
    set_tests_properties(tst_cups PROPERTIES TIMEOUT 30)
  endif()
  printypo_test(tst_windows_printing)
  if(NOT WIN32)
    target_sources(tst_windows_printing PRIVATE
      src/printing/WindowsIpp.cpp
      src/printing/WindowsPrintSchema.cpp)
  endif()
  printypo_test(tst_paper_geometry)
  printypo_test(tst_composition)
  printypo_test(tst_multipage_pdf)
  printypo_test(tst_project_store)
  printypo_test(tst_recovery)
  printypo_test(tst_tone_engine)
  printypo_test(tst_job_recovery)
  printypo_test(tst_paper_catalog)
  find_program(DBUS_RUN_SESSION dbus-run-session)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND DBUS_RUN_SESSION AND TARGET Qt6::DBus)
    printypo_test(tst_desktop_portal "${DBUS_RUN_SESSION}" --)
    target_link_libraries(tst_desktop_portal PRIVATE Qt6::DBus)
    add_dependencies(tst_desktop_portal printypo)
    target_compile_definitions(tst_desktop_portal PRIVATE PRINTYPO_BINARY="$<TARGET_FILE:printypo>")
    set_property(TEST tst_desktop_portal APPEND PROPERTY ENVIRONMENT PRINTYPO_TEST_PORTAL=1)
  endif()
  printypo_test(tst_collage_templates)
  printypo_test(tst_sheet_layout)
  printypo_test(tst_slot_layout)
  printypo_test(tst_page_text)
  printypo_test(tst_i18n)
  add_dependencies(tst_i18n printypo_source_messages)
  target_compile_definitions(tst_i18n PRIVATE PRINTYPO_SOURCE_MESSAGES="${source_messages}")
  printypo_test(tst_about_dialog)
  printypo_test(tst_english_ui)

  add_executable(tst_runtime_targets tests/tst_runtime_targets.cpp)
  target_link_libraries(tst_runtime_targets PRIVATE Qt6::Test)
  target_compile_definitions(tst_runtime_targets PRIVATE
    PRINTYPO_BINARY="$<TARGET_FILE:printypo>"
    PRINTYPO_EVIDENCE_DIR="${CMAKE_BINARY_DIR}/evidence")
  add_dependencies(tst_runtime_targets printypo)
  add_test(NAME tst_runtime_targets COMMAND tst_runtime_targets)
  set_tests_properties(tst_runtime_targets PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen;PRINTYPO_NO_CUPS=1")
endif()
