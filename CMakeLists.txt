cmake_minimum_required(VERSION 3.20)
project(SONIT LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

add_library(sonit_input src/terminal/input/keyboard.cpp)
target_include_directories(sonit_input PUBLIC src)

add_executable(sonit
    apps/sonit/main.cpp
    src/terminal/runtime/session.cpp
)
target_link_libraries(sonit PRIVATE sonit_input)

include(CTest)
if(BUILD_TESTING)
    add_executable(keyboard_test tests/unit/keyboard.cpp)
    target_link_libraries(keyboard_test PRIVATE sonit_input)
    add_test(NAME keyboard_input COMMAND keyboard_test)
    find_package(Python3 COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME terminal_session COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/terminal/session.py $<TARGET_FILE:sonit>)
    endif()
endif()
