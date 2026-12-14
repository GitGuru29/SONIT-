cmake_minimum_required(VERSION 3.20)
project(sonit_hybrid VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)

find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    message(STATUS "nlohmann_json not found; fetching v3.11.3")
    FetchContent_Declare(nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

option(HYBRID_BUILD_UI "Fetch FTXUI for the Phase 5 interface" ON)
if(HYBRID_BUILD_UI)
    FetchContent_Declare(ftxui
        GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
        GIT_TAG v6.1.9
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(ftxui)
endif()

add_executable(hybrid-smoke src/main.cpp src/sidecar.cpp)
target_include_directories(hybrid-smoke PRIVATE src)
target_link_libraries(hybrid-smoke PRIVATE
    nlohmann_json::nlohmann_json
    PkgConfig::MPV)
target_compile_options(hybrid-smoke PRIVATE -Wall -Wextra -Wpedantic)

add_executable(hybrid-player-smoke
    src/player_smoke.cpp
    src/player.cpp
    src/sidecar.cpp)
target_include_directories(hybrid-player-smoke PRIVATE src)
target_link_libraries(hybrid-player-smoke PRIVATE
    nlohmann_json::nlohmann_json
    PkgConfig::MPV)
target_compile_options(hybrid-player-smoke PRIVATE -Wall -Wextra -Wpedantic)

if(HYBRID_BUILD_UI)
    add_executable(hybrid-ui
        src/ui_main.cpp
        src/ui.cpp
        src/player.cpp
        src/sidecar.cpp)
    target_include_directories(hybrid-ui PRIVATE src)
    target_link_libraries(hybrid-ui PRIVATE
        nlohmann_json::nlohmann_json
        PkgConfig::MPV
        component)
    target_compile_options(hybrid-ui PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME hybrid_sidecar_smoke
            COMMAND hybrid-smoke
                --python ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                --query "")
        add_test(NAME hybrid_player_smoke
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/player_smoke.py
                $<TARGET_FILE:hybrid-player-smoke>
                ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                ${Python3_EXECUTABLE})
        set_tests_properties(hybrid_player_smoke PROPERTIES TIMEOUT 60)
        if(HYBRID_BUILD_UI)
            add_test(NAME hybrid_ui_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_smoke.py
                    $<TARGET_FILE:hybrid-ui>
                    ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                    ${Python3_EXECUTABLE})
            set_tests_properties(hybrid_ui_smoke PROPERTIES TIMEOUT 60)

            add_test(NAME hybrid_providers_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/providers_smoke.py
                    $<TARGET_FILE:hybrid-smoke>
                    $<TARGET_FILE:hybrid-player-smoke>
                    ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                    ${Python3_EXECUTABLE}
                    $<TARGET_FILE:hybrid-ui>)
            set_tests_properties(hybrid_providers_smoke PROPERTIES TIMEOUT 90)

            add_test(NAME hybrid_youtube_music_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/youtube_music_smoke.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                    ${Python3_EXECUTABLE}
                    $<TARGET_FILE:hybrid-ui>)
            set_tests_properties(hybrid_youtube_music_smoke PROPERTIES TIMEOUT 90)
        else()
            add_test(NAME hybrid_providers_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/providers_smoke.py
                    $<TARGET_FILE:hybrid-smoke>
                    $<TARGET_FILE:hybrid-player-smoke>
                    ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                    ${Python3_EXECUTABLE})
            set_tests_properties(hybrid_providers_smoke PROPERTIES TIMEOUT 90)

            add_test(NAME hybrid_youtube_music_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/youtube_music_smoke.py
                    ${CMAKE_CURRENT_SOURCE_DIR}/backend.py
                    ${Python3_EXECUTABLE})
            set_tests_properties(hybrid_youtube_music_smoke PROPERTIES TIMEOUT 90)
        endif()
    endif()
endif()
