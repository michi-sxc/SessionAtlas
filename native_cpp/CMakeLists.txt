cmake_minimum_required(VERSION 3.20)

project(SessionAtlasNativeCpp LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SESSION_ATLAS_BUILD_TOOLS "Build Session Atlas native command-line tools" ON)
option(SESSION_ATLAS_BUILD_TESTS "Build focused Session Atlas native tests" OFF)
option(SESSION_ATLAS_DEMO_BUILD "Build the limited Session Atlas demo edition" OFF)
set(SESSION_ATLAS_DEMO_PROJECT_LIMIT 50 CACHE STRING "Maximum FL project files scanned or shown in demo builds")
set(SESSION_ATLAS_DEMO_SAMPLE_LIMIT 100 CACHE STRING "Maximum sample rows shown in demo builds")
set(SESSION_ATLAS_DEMO_MIDI_LIMIT 100 CACHE STRING "Maximum MIDI pattern rows shown in demo builds")

function(session_atlas_apply_demo_definitions target_name visibility)
    if(SESSION_ATLAS_DEMO_BUILD)
        target_compile_definitions(${target_name} ${visibility}
            SESSION_ATLAS_DEMO_BUILD=1
            SESSION_ATLAS_DEMO_PROJECT_LIMIT=${SESSION_ATLAS_DEMO_PROJECT_LIMIT}
            SESSION_ATLAS_DEMO_SAMPLE_LIMIT=${SESSION_ATLAS_DEMO_SAMPLE_LIMIT}
            SESSION_ATLAS_DEMO_MIDI_LIMIT=${SESSION_ATLAS_DEMO_MIDI_LIMIT}
        )
    endif()
endfunction()

add_library(session_atlas_core STATIC
    src/flp_parser.cpp
    src/flp_repair.cpp
    src/flp_utils.cpp
    src/json_writer.cpp
    src/midi_export.cpp
    src/midi_similarity.cpp
    src/playlist_preview.cpp
    src/sample_similarity.cpp
    src/score_export.cpp
    src/text_encoding.cpp
)

target_compile_definitions(session_atlas_core PUBLIC UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_include_directories(session_atlas_core PUBLIC src)
target_link_libraries(session_atlas_core PUBLIC Bcrypt Mfplat Mfreadwrite Mfuuid Ole32)
session_atlas_apply_demo_definitions(session_atlas_core PUBLIC)

add_library(session_atlas_catalog STATIC
    src/catalog_actions.cpp
    src/catalog_builder.cpp
    src/project_history.cpp
    src/catalog_service.cpp
    src/catalog_schema.cpp
    src/sqlite_store.cpp
)

target_link_libraries(session_atlas_catalog PUBLIC session_atlas_core Shell32 User32)
session_atlas_apply_demo_definitions(session_atlas_catalog PUBLIC)

if(SESSION_ATLAS_BUILD_TESTS)
enable_testing()

add_executable(session_atlas_sample_search_health_test
    src/sample_search_health_test.cpp
)
target_link_libraries(session_atlas_sample_search_health_test PRIVATE session_atlas_catalog)

add_executable(session_atlas_note_properties_test
    src/note_properties_test.cpp
)
target_link_libraries(session_atlas_note_properties_test PRIVATE session_atlas_core)
add_test(
    NAME session_atlas_note_properties_test
    COMMAND session_atlas_note_properties_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-flp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-fst"
)

add_executable(session_atlas_flp_corpus_test
    src/flp_corpus_test.cpp
)
target_link_libraries(session_atlas_flp_corpus_test PRIVATE session_atlas_core)
add_test(
    NAME session_atlas_flp_corpus_test
    COMMAND session_atlas_flp_corpus_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-flp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-fst"
)

add_executable(session_atlas_catalog_sync_test
    src/catalog_sync_test.cpp
)
target_link_libraries(session_atlas_catalog_sync_test PRIVATE session_atlas_catalog)
add_test(
    NAME session_atlas_catalog_sync_test
    COMMAND session_atlas_catalog_sync_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-flp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../dist/SessionAtlasApp/sqlite3.dll"
)

add_executable(session_atlas_project_family_test
    src/project_family_test.cpp
)
target_link_libraries(session_atlas_project_family_test PRIVATE session_atlas_catalog)
add_test(
    NAME session_atlas_project_family_test
    COMMAND session_atlas_project_family_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../test-flp"
        "${CMAKE_CURRENT_SOURCE_DIR}/../dist/SessionAtlasApp/sqlite3.dll"
)

add_executable(session_atlas_project_history_test
    src/project_history_test.cpp
)
target_link_libraries(session_atlas_project_history_test PRIVATE session_atlas_catalog)
add_test(
    NAME session_atlas_project_history_test
    COMMAND session_atlas_project_history_test
        "${CMAKE_CURRENT_SOURCE_DIR}/../dist/SessionAtlasApp/sqlite3.dll"
)
endif()

if(SESSION_ATLAS_BUILD_TOOLS)
add_executable(session_atlas_flp_probe
    src/main.cpp
)

target_link_libraries(session_atlas_flp_probe PRIVATE session_atlas_core)

add_executable(session_atlas_midi_export
    src/midi_export_cli.cpp
)

target_link_libraries(session_atlas_midi_export PRIVATE session_atlas_core)

add_executable(session_atlas_midi_similarity_probe
    src/midi_similarity_probe.cpp
)

target_link_libraries(session_atlas_midi_similarity_probe PRIVATE session_atlas_core)

add_executable(session_atlas_sample_similarity_probe
    src/sample_similarity_probe.cpp
)

target_link_libraries(session_atlas_sample_similarity_probe PRIVATE session_atlas_core)

add_executable(session_atlas_diff_probe
    src/project_diff_probe.cpp
)

target_link_libraries(session_atlas_diff_probe PRIVATE session_atlas_catalog)

add_executable(session_atlas_flp_repair
    src/flp_repair_cli.cpp
)

target_link_libraries(session_atlas_flp_repair PRIVATE session_atlas_core)

add_executable(session_atlas_catalog_probe
    src/catalog_probe.cpp
)

target_link_libraries(session_atlas_catalog_probe PRIVATE session_atlas_catalog)

add_executable(session_atlas_scan
    src/catalog_scan.cpp
)

target_link_libraries(session_atlas_scan PRIVATE session_atlas_catalog)

add_executable(session_atlas_query
    src/catalog_query.cpp
)

target_link_libraries(session_atlas_query PRIVATE session_atlas_catalog)

add_executable(session_atlas_job_probe
    src/catalog_job_probe.cpp
)

target_link_libraries(session_atlas_job_probe PRIVATE session_atlas_catalog)

add_executable(session_atlas_perf_bench
    src/perf_bench.cpp
)

target_link_libraries(session_atlas_perf_bench PRIVATE session_atlas_catalog)

set(SESSION_ATLAS_TOOL_TARGETS
    session_atlas_flp_probe
    session_atlas_flp_repair
    session_atlas_midi_export
    session_atlas_midi_similarity_probe
    session_atlas_sample_similarity_probe
    session_atlas_diff_probe
    session_atlas_catalog_probe
    session_atlas_scan
    session_atlas_query
    session_atlas_job_probe
    session_atlas_perf_bench
)
    

if(MINGW)
    # Only CLIs with wmain need MinGW's Unicode startup shim
    set(SESSION_ATLAS_WIDE_ENTRYPOINT_TARGETS
        session_atlas_flp_probe
        session_atlas_flp_repair
        session_atlas_midi_export
        session_atlas_catalog_probe
        session_atlas_scan
        session_atlas_query
        session_atlas_job_probe
        session_atlas_perf_bench
    )
    foreach(tool_target IN LISTS SESSION_ATLAS_WIDE_ENTRYPOINT_TARGETS)
        target_link_options(${tool_target} PRIVATE -municode)
    endforeach()
endif()
endif()

if(MSVC)
    target_compile_options(session_atlas_core PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_catalog PRIVATE /W4 /permissive- /EHsc)
    if(SESSION_ATLAS_BUILD_TOOLS)
    target_compile_options(session_atlas_flp_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_flp_repair PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_midi_export PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_midi_similarity_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_sample_similarity_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_diff_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_catalog_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_scan PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_query PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_job_probe PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_perf_bench PRIVATE /W4 /permissive- /EHsc)
    endif()
    if(SESSION_ATLAS_BUILD_TESTS)
    target_compile_options(session_atlas_sample_search_health_test PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_note_properties_test PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_flp_corpus_test PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_project_family_test PRIVATE /W4 /permissive- /EHsc)
    target_compile_options(session_atlas_project_history_test PRIVATE /W4 /permissive- /EHsc)
    endif()
else()
    target_compile_options(session_atlas_core PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_catalog PRIVATE -Wall -Wextra -Wpedantic)
    if(SESSION_ATLAS_BUILD_TOOLS)
    target_compile_options(session_atlas_flp_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_flp_repair PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_midi_export PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_midi_similarity_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_sample_similarity_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_diff_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_catalog_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_scan PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_query PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_job_probe PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_perf_bench PRIVATE -Wall -Wextra -Wpedantic)
    endif()
    if(SESSION_ATLAS_BUILD_TESTS)
    target_compile_options(session_atlas_sample_search_health_test PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_note_properties_test PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_flp_corpus_test PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_project_family_test PRIVATE -Wall -Wextra -Wpedantic)
    target_compile_options(session_atlas_project_history_test PRIVATE -Wall -Wextra -Wpedantic)
    endif()
endif()
