cmake_minimum_required(VERSION 3.20)
project(sonit_hybrid VERSION 0.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

include(FetchContent)

find_package(PkgConfig REQUIRED)
pkg_check_modules(MPV REQUIRED IMPORTED_TARGET mpv)
pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
pkg_check_modules(OPENSSL REQUIRED IMPORTED_TARGET openssl)

find_package(nlohmann_json 3.11 QUIET)
if(NOT nlohmann_json_FOUND)
    message(STATUS "nlohmann_json not found; fetching v3.11.3")
    FetchContent_Declare(nlohmann_json
        GIT_REPOSITORY https://github.com/nlohmann/json.git
        GIT_TAG v3.11.3
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(nlohmann_json)
endif()

option(HYBRID_BUILD_UI "Fetch FTXUI for the terminal interface" ON)
if(HYBRID_BUILD_UI)
    FetchContent_Declare(ftxui
        GIT_REPOSITORY https://github.com/ArthurSonzogni/FTXUI.git
        GIT_TAG v6.1.9
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(ftxui)
endif()

add_library(sonit_providers STATIC
    src/providers/common.cpp
    src/providers/crypto.cpp
    src/providers/http_client.cpp
    src/providers/local_provider.cpp
    src/providers/subsonic_provider.cpp
    src/providers/jellyfin_provider.cpp
    src/providers/google_auth.cpp
    src/providers/mpris.cpp
    src/providers/youtube_music_provider.cpp
    src/providers/provider_service.cpp
)
target_include_directories(sonit_providers PUBLIC src)
target_link_libraries(sonit_providers PUBLIC
    nlohmann_json::nlohmann_json
    PkgConfig::CURL
    PkgConfig::OPENSSL)
target_compile_options(sonit_providers PRIVATE -Wall -Wextra -Wpedantic)

add_executable(hybrid-smoke src/main.cpp)
target_link_libraries(hybrid-smoke PRIVATE sonit_providers)
target_compile_options(hybrid-smoke PRIVATE -Wall -Wextra -Wpedantic)

add_executable(hybrid-player-smoke
    src/player_smoke.cpp
    src/player.cpp)
target_link_libraries(hybrid-player-smoke PRIVATE
    sonit_providers
    PkgConfig::MPV)
target_compile_options(hybrid-player-smoke PRIVATE -Wall -Wextra -Wpedantic)

if(HYBRID_BUILD_UI)
    add_executable(hybrid-ui
        src/ui_main.cpp
        src/ui.cpp
        src/player.cpp)
    target_link_libraries(hybrid-ui PRIVATE
        sonit_providers
        PkgConfig::MPV
        component)
    target_compile_options(hybrid-ui PRIVATE -Wall -Wextra -Wpedantic)
endif()

include(CTest)
if(BUILD_TESTING)
    add_test(NAME hybrid_provider_self_test
        COMMAND hybrid-smoke --self-test)
    add_test(NAME hybrid_local_smoke
        COMMAND hybrid-smoke --query "")
    set_tests_properties(hybrid_local_smoke PROPERTIES
        ENVIRONMENT "SONIT_PROVIDER=local")

    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME hybrid_player_smoke
            COMMAND ${Python3_EXECUTABLE}
                ${CMAKE_CURRENT_SOURCE_DIR}/tests/player_smoke.py
                $<TARGET_FILE:hybrid-player-smoke>)
        set_tests_properties(hybrid_player_smoke PROPERTIES TIMEOUT 60)

        if(HYBRID_BUILD_UI)
            add_test(NAME hybrid_ui_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_smoke.py
                    $<TARGET_FILE:hybrid-ui>)
            set_tests_properties(hybrid_ui_smoke PROPERTIES TIMEOUT 60)

            add_test(NAME hybrid_providers_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/providers_smoke.py
                    $<TARGET_FILE:hybrid-smoke>
                    $<TARGET_FILE:hybrid-player-smoke>
                    $<TARGET_FILE:hybrid-ui>)
            set_tests_properties(hybrid_providers_smoke PROPERTIES TIMEOUT 90)

            add_test(NAME hybrid_youtube_music_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/youtube_music_smoke.py
                    $<TARGET_FILE:hybrid-smoke>
                    $<TARGET_FILE:hybrid-ui>)
            set_tests_properties(hybrid_youtube_music_smoke PROPERTIES TIMEOUT 90)
        else()
            add_test(NAME hybrid_providers_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/providers_smoke.py
                    $<TARGET_FILE:hybrid-smoke>
                    $<TARGET_FILE:hybrid-player-smoke>)
            set_tests_properties(hybrid_providers_smoke PROPERTIES TIMEOUT 90)

            add_test(NAME hybrid_youtube_music_smoke
                COMMAND ${Python3_EXECUTABLE}
                    ${CMAKE_CURRENT_SOURCE_DIR}/tests/youtube_music_smoke.py
                    $<TARGET_FILE:hybrid-smoke>)
            set_tests_properties(hybrid_youtube_music_smoke PROPERTIES TIMEOUT 90)
        endif()
    endif()
endif()
