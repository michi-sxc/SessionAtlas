cmake_minimum_required(VERSION 3.20)

# The repo-root VERSION file is the only place the app version is written
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION" SESSION_ATLAS_FILE_VERSION LIMIT_COUNT 1)
project(SessionAtlasNativeUi VERSION ${SESSION_ATLAS_FILE_VERSION} LANGUAGES CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../VERSION")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
# Plain variable, so a VERSION change is never masked by an old cache entry
set(SESSION_ATLAS_VERSION_OVERRIDE "" CACHE STRING "Build with this version instead of the VERSION file")
if(SESSION_ATLAS_VERSION_OVERRIDE)
    set(SESSION_ATLAS_VERSION "${SESSION_ATLAS_VERSION_OVERRIDE}")
else()
    set(SESSION_ATLAS_VERSION "${PROJECT_VERSION}")
endif()
set(SESSION_ATLAS_LICENSE_API_URL "https://session-atlas-delivery.session-atlas.workers.dev/license/activate" CACHE STRING "Session Atlas license activation endpoint")
set(SESSION_ATLAS_UPDATE_API_URL "https://session-atlas-delivery.session-atlas.workers.dev/update/latest" CACHE STRING "Session Atlas update metadata endpoint")
option(SESSION_ATLAS_DEMO_BUILD "Build the limited Session Atlas demo edition" OFF)
set(SESSION_ATLAS_DEMO_PROJECT_LIMIT 50 CACHE STRING "Maximum FL project files scanned or shown in demo builds")
set(SESSION_ATLAS_DEMO_SAMPLE_LIMIT 100 CACHE STRING "Maximum sample rows shown in demo builds")
set(SESSION_ATLAS_DEMO_MIDI_LIMIT 100 CACHE STRING "Maximum MIDI pattern rows shown in demo builds")

set(SESSION_ATLAS_VERSION_PATCH "${PROJECT_VERSION_PATCH}")
if("${SESSION_ATLAS_VERSION_PATCH}" STREQUAL "")
    set(SESSION_ATLAS_VERSION_PATCH 0)
endif()
set(SESSION_ATLAS_VERSION_TWEAK "${PROJECT_VERSION_TWEAK}")
if("${SESSION_ATLAS_VERSION_TWEAK}" STREQUAL "")
    set(SESSION_ATLAS_VERSION_TWEAK 0)
endif()
if(SESSION_ATLAS_DEMO_BUILD)
    set(SESSION_ATLAS_RESOURCE_APP_NAME "Session Atlas Demo")
    set(SESSION_ATLAS_RESOURCE_EXE_NAME "SessionAtlasDemo.exe")
else()
    set(SESSION_ATLAS_RESOURCE_APP_NAME "Session Atlas")
    set(SESSION_ATLAS_RESOURCE_EXE_NAME "SessionAtlas.exe")
endif()

if(WIN32)
    enable_language(RC)
    configure_file(
        session_atlas_native_ui.rc.in
        "${CMAKE_CURRENT_BINARY_DIR}/session_atlas_native_ui.rc"
        @ONLY
    )
    set(SESSION_ATLAS_RC_FILE "${CMAKE_CURRENT_BINARY_DIR}/session_atlas_native_ui.rc")
    if(MINGW)
        set(SESSION_ATLAS_WIN_ICON_OBJECT "${CMAKE_CURRENT_BINARY_DIR}/session_atlas_native_ui_icon.o")
        add_custom_command(
            OUTPUT "${SESSION_ATLAS_WIN_ICON_OBJECT}"
            COMMAND "${CMAKE_RC_COMPILER}" -O coff -i "${SESSION_ATLAS_RC_FILE}" -o "${SESSION_ATLAS_WIN_ICON_OBJECT}"
            WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}"
            DEPENDS "${SESSION_ATLAS_RC_FILE}" ../assets/logo_64.ico
            VERBATIM
        )
        set(SESSION_ATLAS_WIN_RESOURCES "${SESSION_ATLAS_WIN_ICON_OBJECT}")
    else()
        set(SESSION_ATLAS_WIN_RESOURCES "${SESSION_ATLAS_RC_FILE}")
    endif()
endif()

find_package(Qt6 REQUIRED COMPONENTS Widgets Network Svg)

set(SESSION_ATLAS_BUILD_TOOLS OFF CACHE BOOL "Build Session Atlas native command-line tools" FORCE)
add_subdirectory(../native_cpp native_cpp_build)

set(SESSION_ATLAS_UI_SOURCES
    src/app_theme.cpp
    src/app_icons.cpp
    src/app_icons.h
    src/app_settings.h
    src/app_theme.h
    src/analytics_view.cpp
    src/analytics_view.h
    src/catalog_controller.cpp
    src/catalog_controller.h
    src/catalog_folder_watcher.cpp
    src/catalog_folder_watcher.h
    src/catalog_view.cpp
    src/catalog_view.h
    src/crash_reporter.cpp
    src/crash_reporter.h
    src/filter_widgets.h
    src/ui_primitives.h
    src/health_issue_table_model.cpp
    src/health_issue_table_model.h
    src/health_view.cpp
    src/health_view.h
    src/license_manager.cpp
    src/license_manager.h
    src/midi_pattern_table_model.cpp
    src/midi_pattern_table_model.h
    src/midi_pattern_detail_dialog.cpp
    src/midi_pattern_detail_dialog.h
    src/midi_patterns_view.cpp
    src/midi_patterns_view.h
    src/native_browser_delegates.cpp
    src/native_browser_delegates.h
    src/native_browser_players.cpp
    src/native_browser_players.h
    src/native_drag_drop.cpp
    src/native_drag_drop.h
    src/native_preview_controller.cpp
    src/native_preview_controller.h
    src/waveform_rendering.cpp
    src/waveform_rendering.h
    src/piano_roll_widget.cpp
    src/update_logic.cpp
    src/update_logic.h
    src/update_manager.cpp
    src/update_manager.h
    src/piano_roll_widget.h
    src/playlist_preview_view.cpp
    src/playlist_preview_view.h
    src/project_history_view.cpp
    src/project_history_view.h
    src/project_table_model.cpp
    src/project_table_model.h
    src/row_highlight_delegate.cpp
    src/row_highlight_delegate.h
    src/scan_error_table_model.cpp
    src/scan_error_table_model.h
    src/scan_errors_view.cpp
    src/scan_errors_view.h
    src/sample_source_table_model.cpp
    src/sample_source_table_model.h
    src/sample_search_folders_dialog.cpp
    src/sample_search_folders_dialog.h
    src/sample_detail_dialog.cpp
    src/sample_detail_dialog.h
    src/sample_table_model.cpp
    src/sample_table_model.h
    src/samples_view.cpp
    src/samples_view.h
    src/main_window.cpp
    src/main_window.h
)

# Shared by the app and the dev-only render gallery
add_library(session_atlas_native_ui_core STATIC ${SESSION_ATLAS_UI_SOURCES})
target_include_directories(session_atlas_native_ui_core PUBLIC src)

add_executable(session_atlas_native_ui
    src/main.cpp
    session_atlas_resources.qrc
    ${SESSION_ATLAS_WIN_RESOURCES}
)

set_target_properties(session_atlas_native_ui PROPERTIES
    WIN32_EXECUTABLE TRUE
)

target_link_libraries(session_atlas_native_ui_core PUBLIC
    Qt6::Widgets
    Qt6::Network
    Qt6::Svg
    session_atlas_catalog
)
target_link_libraries(session_atlas_native_ui PRIVATE session_atlas_native_ui_core)

target_compile_definitions(session_atlas_native_ui_core PUBLIC
    SESSION_ATLAS_VERSION="${SESSION_ATLAS_VERSION}"
    SESSION_ATLAS_LICENSE_API_URL="${SESSION_ATLAS_LICENSE_API_URL}"
    SESSION_ATLAS_UPDATE_API_URL="${SESSION_ATLAS_UPDATE_API_URL}"
)
if(SESSION_ATLAS_DEMO_BUILD)
    target_compile_definitions(session_atlas_native_ui_core PUBLIC
        SESSION_ATLAS_DEMO_BUILD=1
        SESSION_ATLAS_DEMO_PROJECT_LIMIT=${SESSION_ATLAS_DEMO_PROJECT_LIMIT}
        SESSION_ATLAS_DEMO_SAMPLE_LIMIT=${SESSION_ATLAS_DEMO_SAMPLE_LIMIT}
        SESSION_ATLAS_DEMO_MIDI_LIMIT=${SESSION_ATLAS_DEMO_MIDI_LIMIT}
    )
endif()

if(WIN32)
    target_link_libraries(session_atlas_native_ui_core PUBLIC winmm mfplat mfreadwrite mfuuid ole32 dwmapi crypt32 dbghelp)
endif()

if(MSVC)
    target_compile_options(session_atlas_native_ui_core PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
    target_compile_options(session_atlas_native_ui PRIVATE /W4 /permissive- /EHsc /Zc:__cplusplus)
endif()

option(SESSION_ATLAS_BUILD_UI_TESTS "Build the app's unit tests" OFF)
if(SESSION_ATLAS_BUILD_UI_TESTS)
    enable_testing()
    add_executable(session_atlas_update_logic_test tests/update_logic_test.cpp src/update_logic.cpp)
    target_include_directories(session_atlas_update_logic_test PRIVATE src)
    target_link_libraries(session_atlas_update_logic_test PRIVATE Qt6::Core)
    add_test(NAME session_atlas_update_logic_test COMMAND session_atlas_update_logic_test)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(session_atlas_catalog_folder_watcher_test tests/catalog_folder_watcher_test.cpp src/catalog_folder_watcher.cpp src/catalog_folder_watcher.h)
    target_include_directories(session_atlas_catalog_folder_watcher_test PRIVATE src)
    target_link_libraries(session_atlas_catalog_folder_watcher_test PRIVATE Qt6::Core Qt6::Test)
    set_target_properties(session_atlas_catalog_folder_watcher_test PROPERTIES AUTOMOC ON)
    add_test(NAME session_atlas_catalog_folder_watcher_test COMMAND session_atlas_catalog_folder_watcher_test)
    add_executable(session_atlas_project_view_test tests/project_view_test.cpp session_atlas_resources.qrc)
    target_link_libraries(session_atlas_project_view_test PRIVATE session_atlas_native_ui_core)
    add_test(NAME session_atlas_project_view_test COMMAND session_atlas_project_view_test)
    set_tests_properties(session_atlas_project_view_test PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endif()

option(SESSION_ATLAS_BUILD_UI_GALLERY "Build the dev-only offscreen render gallery" OFF)
if(SESSION_ATLAS_BUILD_UI_GALLERY)
    add_executable(session_atlas_ui_gallery tools/ui_gallery.cpp session_atlas_resources.qrc)
    target_link_libraries(session_atlas_ui_gallery PRIVATE session_atlas_native_ui_core)
endif()
