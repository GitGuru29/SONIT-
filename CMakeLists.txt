cmake_minimum_required(VERSION 3.20)
project(SONIT LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(sonit_input src/terminal/input/keyboard.cpp src/terminal/input/mouse.cpp
    src/terminal/graphics/kitty_probe.cpp)
target_include_directories(sonit_input PUBLIC src)

find_package(ICU REQUIRED COMPONENTS uc i18n)
add_library(sonit_layout src/terminal/layout/cell_row.cpp src/terminal/renderer/ansi.cpp
    src/terminal/theme/theme.cpp src/terminal/components/player.cpp)
target_include_directories(sonit_layout PUBLIC src)
target_link_libraries(sonit_layout PRIVATE ICU::uc ICU::i18n)

add_executable(sonit
    apps/sonit/main.cpp
    src/terminal/runtime/mouse_capability.cpp
    src/terminal/runtime/session.cpp
)
find_library(TERMINFO_LIBRARY NAMES tinfo ncursesw ncurses REQUIRED)
target_link_libraries(sonit PRIVATE sonit_input sonit_layout ${TERMINFO_LIBRARY})

include(CTest)
if(BUILD_TESTING)
    add_executable(probe_test tests/unit/kitty_probe.cpp)
    target_link_libraries(probe_test PRIVATE sonit_input)
    add_test(NAME kitty_probe COMMAND probe_test)
    add_executable(demo_test tests/unit/demo_playback.cpp)
    target_link_libraries(demo_test PRIVATE sonit_layout)
    add_test(NAME demo_playback COMMAND demo_test)
    add_executable(player_test tests/unit/player.cpp)
    target_link_libraries(player_test PRIVATE sonit_layout)
    add_test(NAME themed_player COMMAND player_test)
    add_executable(ansi_test tests/unit/ansi.cpp)
    target_link_libraries(ansi_test PRIVATE sonit_layout)
    add_test(NAME ansi_diff COMMAND ansi_test)
    add_executable(cell_row_test tests/unit/cell_row.cpp)
    target_link_libraries(cell_row_test PRIVATE sonit_layout)
    add_test(NAME unicode_cell_row COMMAND cell_row_test)
    add_executable(keyboard_test tests/unit/keyboard.cpp)
    target_link_libraries(keyboard_test PRIVATE sonit_input)
    add_test(NAME keyboard_input COMMAND keyboard_test)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME terminal_session COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/terminal/session.py $<TARGET_FILE:sonit>)
    endif()
endif()
